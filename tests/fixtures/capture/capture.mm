// Captures saved states, parameter tables and reference audio from a released ST DN binary (hosted VST3 + AU).
//   CFFIXED_USER_HOME=<empty folder> capture <vst3> <au> <version> <outdir>
// The bundles are loaded where they are: nothing is installed or registered with the system (the AU's factory function
// is registered inside this process only).
// Presets, A / B, undo, "Save" and the drags are mouse events in the 0.1.0 editor: a later editor needs other coordinates (look at
// <version>-editor-*.png).
#import <AppKit/AppKit.h>
#include <AudioToolbox/AudioToolbox.h>
#include <dlfcn.h>
#include <objc/runtime.h>
#define JUCE_DONT_DECLARE_PROJECTINFO 1
#include <JuceHeader.h>
#include "../../StateCompatShared.h"
#pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"
using namespace juce;

static void pump (int ms) { MessageManager::getInstance()->runDispatchLoopUntil (ms); }
static void die (const String& s) { std::cout << "ERROR " << s << std::endl; _exit (1); }
static std::unique_ptr<XmlElement> xmlOf (const MemoryBlock& mb) { return AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize()); }
static String uiAttr (const MemoryBlock& mb, const char* name) { auto x = xmlOf (mb); auto* u = x->getChildByName ("UI"); return u == nullptr ? String() : u->getStringAttribute (name); }

//==============================================================================
struct Host
{
    std::unique_ptr<AudioPluginInstance> p;
    juce::AudioBuffer<float> buf;
    double rate; int block;
    String uid; PluginDescription desc;

    /** `prepared`: ready to play, two blocks of silence through. */
    Host (const String& path, double sr = 48000.0, int blockSize = 512, int channels = 2, bool prepared = true) : rate (sr), block (blockSize)
    {
        static VST3PluginFormat fmt;
        OwnedArray<PluginDescription> d;
        fmt.findAllTypesForFile (d, path);
        if (d.isEmpty()) die ("no VST3 in " + path);
        uid = d[0]->createIdentifierString();
        desc = *d[0];
        String err;
        p = fmt.createInstanceFromDescription (*d[0], sr, block, err);
        if (p == nullptr) die (err);
        AudioProcessor::BusesLayout layout;
        layout.inputBuses.add (AudioChannelSet::canonicalChannelSet (channels)); layout.outputBuses.add (AudioChannelSet::canonicalChannelSet (channels));
        if (! p->setBusesLayout (layout) || p->getTotalNumInputChannels() != channels) die ("layout");
        buf.setSize (channels, block);
        if (prepared) { p->prepareToPlay (sr, block); run (2); }
    }
    ~Host() { p->releaseResources(); p = nullptr; pump (30); }
    void run (int blocks) { MidiBuffer m; for (int i = 0; i < blocks; ++i) { buf.clear(); p->processBlock (buf, m); } }
    void settle() { run (2); pump (60); run (4); pump (40); run (2); }
    void set (int i, float v) { p->getParameters()[i]->setValue (v); }
    MemoryBlock stateNow()   // the IComponent chunk: what the DAW stores and hands back
    {
        MemoryBlock mb; p->getStateInformation (mb);
        auto xml = AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize());
        if (xml == nullptr) die ("host state");
        for (auto* e : xml->getChildIterator())
            if (e->hasTagName ("IComponent")) { MemoryBlock r; r.fromBase64Encoding (e->getAllSubText()); return r; }
        die ("no IComponent"); return {};
    }
    MemoryBlock component() { settle(); return stateNow(); }
    void restore (const MemoryBlock& comp)
    {
        XmlElement root ("VST3PluginState");
        root.createNewChildElement ("IComponent")->addTextElement (comp.toBase64Encoding());
        MemoryBlock mb; AudioProcessor::copyXmlToBinary (root, mb);
        p->setStateInformation (mb.getData(), (int) mb.getSize());
    }
    void load (const MemoryBlock& comp) { restore (comp); settle(); }
    /** Playback from a cold start. */
    compat::Rendered render (const compat::RenderSpec& spec)
    {
        p->releaseResources(); p->prepareToPlay (rate, block);
        return play (spec);
    }
    compat::Rendered play (const compat::RenderSpec& spec)
    {
        MidiBuffer m;
        return compat::play (spec, [&] (juce::AudioBuffer<float>& b, int) { p->processBlock (b, m); },
                             [&] (const char* id, float v)
                             {
                                 const auto hash = String ((uint32) (String (id).hashCode() & 0x7fffffff));
                                 for (auto* q : p->getParameters())
                                     if (dynamic_cast<HostedAudioProcessorParameter*> (q)->getParameterID() == hash) { q->setValue (v); return; }
                                 die ("no parameter " + String (id));
                             });
    }
    std::vector<float> values() { std::vector<float> v; for (auto* q : p->getParameters()) v.push_back (q->getValue()); return v; }
};

//==============================================================================
static AudioComponent registerAu (const String& path)
{
    auto* h = dlopen ((path + "/Contents/MacOS/ST DN").toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
    if (h == nullptr) die (dlerror());
    auto f = (AudioComponentFactoryFunction) dlsym (h, "ST_DNAUFactory");
    if (f == nullptr) die ("no AU factory");
    AudioComponentDescription d { kAudioUnitType_Effect, 'Stdn', 'StAu', 0, 0 };
    return AudioComponentRegister (&d, CFSTR ("Compat: ST DN"), 0x7fff0000, f);
}
struct Au
{
    AudioUnit u = nullptr;
    juce::AudioBuffer<float> in { 2, 512 }, out { 2, 512 };
    Float64 time = 0;
    Au (AudioComponent c)
    {
        if (AudioComponentInstanceNew (c, &u) != noErr) die ("AU new");
        Float64 sr = 48000.0;
        for (auto scope : { kAudioUnitScope_Input, kAudioUnitScope_Output }) AudioUnitSetProperty (u, kAudioUnitProperty_SampleRate, scope, 0, &sr, sizeof sr);
        UInt32 frames = 512; AudioUnitSetProperty (u, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, sizeof frames);
        AURenderCallbackStruct cb { pull, this };
        AudioUnitSetProperty (u, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof cb);
        AudioUnitInitialize (u);
    }
    ~Au() { AudioUnitUninitialize (u); AudioComponentInstanceDispose (u); pump (30); }
    static OSStatus pull (void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 n, AudioBufferList* l)
    {
        auto& a = *static_cast<Au*> (self);
        for (UInt32 c = 0; c < l->mNumberBuffers; ++c)
        {
            if (l->mBuffers[c].mData == nullptr) l->mBuffers[c].mData = a.in.getWritePointer ((int) c);
            else memcpy (l->mBuffers[c].mData, a.in.getReadPointer ((int) c), n * 4);
        }
        return noErr;
    }
    void process()
    {
        struct { AudioBufferList l; ::AudioBuffer second; } list;
        list.l.mNumberBuffers = 2;
        for (int c = 0; c < 2; ++c) list.l.mBuffers[c] = { 1, 512 * 4, out.getWritePointer (c) };
        AudioTimeStamp ts {}; ts.mSampleTime = time; ts.mFlags = kAudioTimeStampSampleTimeValid; time += 512;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender (u, &flags, &ts, 0, 512, &list.l) != noErr) die ("AU render");
        for (int c = 0; c < 2; ++c) if (list.l.mBuffers[c].mData != out.getWritePointer (c)) out.copyFrom (c, 0, (const float*) list.l.mBuffers[c].mData, 512);
    }
    void silence (int blocks) { in.clear(); for (int i = 0; i < blocks; ++i) process(); }
    compat::Rendered render (const compat::RenderSpec& spec)
    {
        AudioUnitUninitialize (u); AudioUnitInitialize (u);
        return compat::play (spec, [this] (juce::AudioBuffer<float>& b, int)
        {
            for (int c = 0; c < 2; ++c) in.copyFrom (c, 0, b, c, 0, 512);
            process();
            for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, out, c, 0, 512);
        }, [] (const char*, float) {});
    }
    NSMutableDictionary* info()
    {
        CFPropertyListRef pl = nullptr; UInt32 sz = sizeof pl;
        if (AudioUnitGetProperty (u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &pl, &sz) != noErr) die ("ClassInfo");
        return [(__bridge NSDictionary*) pl mutableCopy];
    }
    MemoryBlock state() { NSData* d = info()[@"jucePluginState"]; return { d.bytes, d.length }; }
    void load (const MemoryBlock& mb)
    {
        auto* i = info(); i[@"jucePluginState"] = [NSData dataWithBytes: mb.getData() length: mb.getSize()];
        CFPropertyListRef pl = (__bridge CFPropertyListRef) i;
        if (AudioUnitSetProperty (u, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &pl, sizeof pl) != noErr) die ("set ClassInfo");
    }
    float get (UInt32 id) { float v = -99; AudioUnitGetParameter (u, id, kAudioUnitScope_Global, 0, &v); return v; }
    double latencySeconds() { Float64 l = -1; UInt32 s = sizeof l; AudioUnitGetProperty (u, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &l, &s); return l; }
    std::vector<AudioUnitParameterID> list()
    {
        UInt32 size = 0; AudioUnitGetPropertyInfo (u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, &size, nullptr);
        std::vector<AudioUnitParameterID> ids (size / 4);
        AudioUnitGetProperty (u, kAudioUnitProperty_ParameterList, kAudioUnitScope_Global, 0, ids.data(), &size);
        return ids;
    }
};

//==============================================================================
static String innerXml (const MemoryBlock& mb) { auto x = xmlOf (mb); return x != nullptr ? x->toString() : String(); }
static MemoryBlock edited (const MemoryBlock& mb, std::function<void (XmlElement&)> edit)
{
    auto x = xmlOf (mb); if (x == nullptr) die ("state xml");
    edit (*x); MemoryBlock r; AudioProcessor::copyXmlToBinary (*x, r); return r;
}
static std::map<String, String> plainValues (const MemoryBlock& mb)
{
    std::map<String, String> m; auto x = xmlOf (mb);
    for (auto* e : x->getChildByName ("STATE")->getChildWithTagNameIterator ("PARAM")) m[e->getStringAttribute ("id")] = e->getStringAttribute ("value");
    return m;
}
static void write (const File& f, const void* data, size_t size)
{
    f.deleteFile(); FileOutputStream o (f); GZIPCompressorOutputStream z (o, 9, GZIPCompressorOutputStream::windowBitsGZIP); z.write (data, size); z.flush();
}
static void write (const File& f, const MemoryBlock& mb) { write (f, mb.getData(), mb.getSize()); }
static void write (const File& f, const String& s) { write (f, s.toRawUTF8(), s.getNumBytesAsUTF8()); }
static String csv (const String& s) { return "\"" + s.replace ("\"", "\"\"") + "\""; }

//==============================================================================
static NSView* pluginView (NSView* v)   // deepest JUCE view inside the host window
{
    NSView* best = nil;
    for (NSView* s in v.subviews) if (NSView* r = pluginView (s)) best = r;
    if (best != nil) return best;
    return [NSStringFromClass ([v class]) hasPrefix: @"JUCEView"] ? v : nil;
}
// the editor window stays off screen: tell JUCE's hit test that it is the one under the pointer
static NSInteger theWindow = 0;
static NSInteger windowAtPoint (id, SEL, NSPoint, NSInteger) { return theWindow; }
static void click (NSView* v, float x, float y)
{
    NSPoint p = NSMakePoint (x, y);
    if (! v.isFlipped) p.y = v.bounds.size.height - p.y;
    p = [v convertPoint: p toView: nil];
    auto ev = [&] (NSEventType t, int n) { return [NSEvent mouseEventWithType: t location: p modifierFlags: 0 timestamp: [[NSProcessInfo processInfo] systemUptime]
                                                  windowNumber: v.window.windowNumber context: nil eventNumber: 0 clickCount: n pressure: 1.0f]; };
    [v mouseMoved: ev (NSEventTypeMouseMoved, 0)]; pump (60);
    [v mouseDown: ev (NSEventTypeLeftMouseDown, 1)];   // nothing in between: the real pointer could take over
    [v mouseUp: ev (NSEventTypeLeftMouseUp, 1)]; pump (250);
}
static void picture (NSView* v, const File& f)
{
    if (auto* rep = [v bitmapImageRepForCachingDisplayInRect: v.bounds])
    {
        [v cacheDisplayInRect: v.bounds toBitmapImageRep: rep];
        [[rep representationUsingType: NSBitmapImageFileTypePNG properties: @{}] writeToFile: [NSString stringWithUTF8String: f.getFullPathName().toRawUTF8()] atomically: YES];
    }
}

static void drag (NSView* v, float x, float y, float dy)
{
    auto at = [&] (float px, float py) { NSPoint p = NSMakePoint (px, py); if (! v.isFlipped) p.y = v.bounds.size.height - p.y; return [v convertPoint: p toView: nil]; };
    auto ev = [&] (NSEventType t, NSPoint p, int n) { return [NSEvent mouseEventWithType: t location: p modifierFlags: 0 timestamp: [[NSProcessInfo processInfo] systemUptime]
                                                             windowNumber: v.window.windowNumber context: nil eventNumber: 0 clickCount: n pressure: 1.0f]; };
    [v mouseMoved: ev (NSEventTypeMouseMoved, at (x, y), 0)]; pump (60);
    [v mouseDown: ev (NSEventTypeLeftMouseDown, at (x, y), 1)];
    for (int i = 1; i <= 6; ++i) [v mouseDragged: ev (NSEventTypeLeftMouseDragged, at (x, y + dy * (float) i / 6.0f), 1)];
    [v mouseUp: ev (NSEventTypeLeftMouseUp, at (x, y + dy), 1)]; pump (250);
}

//==============================================================================
int main (int argc, char** argv)
{
    if (argc < 5) die ("usage");
    ScopedJuceInitialiser_GUI gui;
    Process::setDockIconVisible (false);
    const String vst3 (argv[1]), au (argv[2]), ver (argv[3]);
    const File out { String (argv[4]) };
    out.createDirectory();
    if (SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty()) die ("set CFFIXED_USER_HOME to an empty folder (this tool saves a user preset)");

    auto h = std::make_unique<Host> (vst3);
    auto params = h->p->getParameters();
    const int n = params.size();   // the last one is the VST3 wrapper's own Bypass
    const auto defaults = h->values();
    std::cout << h->uid << " v" << h->desc.version << " params " << n << " latency " << h->p->getLatencySamples()
              << " in/out " << h->p->getTotalNumInputChannels() << "/" << h->p->getTotalNumOutputChannels() << std::endl;
    if (h->desc.version != ver) die ("this is version " + h->desc.version);

    StringArray hostIds; for (auto* q : params) hostIds.add (dynamic_cast<HostedAudioProcessorParameter*> (q)->getParameterID());
    auto idx = [&] (const String& id) { const int i = hostIds.indexOf (String ((uint32) (id.hashCode() & 0x7fffffff))); if (i < 0) die ("no parameter " + id); return i; };
    const int threshold = idx ("threshold"), strength = idx ("strength"), release = idx ("release"), delta = idx ("delta"), bypass = idx ("bypass");
    if (n != 6) die ("parameters");

    ZipFile::Builder sessions;
    auto pack = [&] (const String& name, const MemoryBlock& mb) { sessions.addEntry (new MemoryInputStream (mb, true), 9, name, Time (2026, 11, 18, 12, 0)); };
    const float pts[] = { 0.0f, 0.1f, 0.25f, 0.5f, 0.75f, 0.9f, 1.0f };
    std::vector<std::pair<String, MemoryBlock>> states;
    auto add = [&] (const String& name) { states.push_back ({ name, h->component() }); };
    add ("default");
    const auto defaultPlain = plainValues (states[0].second);
    if ((int) defaultPlain.size() != n - 1) die ("parameters in the state");
    const auto state = [&] (const String& name) -> MemoryBlock { for (auto& s : states) if (s.first == name) return s.second; die ("no state " + name); return {}; };
    const auto fresh = [&] (int channels = 2) { h = nullptr; h = std::make_unique<Host> (vst3, 48000.0, 512, channels); params = h->p->getParameters(); };
    auto steps = [&] (int i) { return params[i]->getNumSteps() < 1000 && params[i]->isDiscrete() ? params[i]->getNumSteps() : 0; };
    auto set = [&] (const char* t, const char* s, const char* r, bool d = false, bool b = false)
    {
        h->set (threshold, params[threshold]->getValueForText (t)); h->set (strength, params[strength]->getValueForText (s)); h->set (release, params[release]->getValueForText (r));
        h->set (delta, d ? 1.0f : 0.0f); h->set (bypass, b ? 1.0f : 0.0f);
    };

    // ---- settings
    set ("-37.4", "41.7", "137.3", true, true); add ("dense");
    {
        const auto plain = plainValues (state ("dense"));
        for (auto& [id, value] : defaultPlain) if (plain.at (id) == value) die ("dense leaves " + id + " at its default");
    }
    set ("-46.3", "63.7", "37.5");        add ("dense_audible");
    set ("-50", "80", "15", true);        add ("delta");
    set ("-43", "95", "22", false, true); add ("bypass");
    set ("-50", "0", "15");               add ("strength_0");
    set ("-90", "100", "1");              add ("threshold_low");
    set ("0", "100", "300");              add ("threshold_high");
    Random random (2026);
    for (int k = 0; k < 8; ++k)
    {
        fresh();
        for (int i : { threshold, strength, release }) h->set (i, random.nextFloat());
        if (k < 4) h->set (threshold, 0.3f + 0.4f * random.nextFloat());   // these are rendered: around the noise
        h->set (delta, k % 4 == 3 ? 1.0f : 0.0f); h->set (bypass, k == 6 ? 1.0f : 0.0f);
        add ("random" + String (k));
    }

    // ---- after use: the noise it has learned is part of the session
    const compat::RenderSpec stereo { "", "", 48000.0, 512, 2, false, false, false }, mono { "", "", 48000.0, 512, 1, false, false, false };
    fresh();  h->render (stereo); add ("learned_stereo");
    fresh (1); h->render (mono);  add ("learned_mono");
    fresh(); set ("-41.5", "88", "64");
    {
        MidiBuffer m;   // bright hiss on the left, the right channel empty: one channel has learned, the other hasn't
        for (int b = 0; b < 200; ++b) { h->buf.clear(); for (int i = 0; i < 512; ++i) h->buf.setSample (0, i, 0.004f * (random.nextFloat() - 0.5f)); h->p->processBlock (h->buf, m); }
        add ("learned_other");
    }
    for (auto* s : { "default", "learned_stereo", "learned_mono", "learned_other" }) std::cout << "  " << s << " profile \"" << uiAttr (state (s), "noiseProfile") << "\"" << std::endl;

    // ---- the real editor (mouse events)
    auto stateAttr = [&] (const MemoryBlock& mb, const char* name) { return xmlOf (mb)->getChildByName ("STATE")->getStringAttribute (name); };
    auto uiText = [&] (const MemoryBlock& mb) { auto x = xmlOf (mb); auto* u = x->getChildByName ("UI"); return u == nullptr ? String ("no UI") : u->toString (XmlElement::TextFormat().singleLine().withoutHeader()); };
    std::unique_ptr<AudioProcessorEditor> ed; NSView* v = nil; float k = 1.0f;
    auto open = [&]
    {
        ed.reset (h->p->createEditorIfNeeded());
        ed->setTopLeftPosition (-4000, 100);
        ed->addToDesktop (ComponentPeer::windowIsTemporary);
        ed->setVisible (true);
        pump (800);
        v = pluginView ((__bridge NSView*) ed->getPeer()->getNativeHandle());
        if (v == nil) die ("no editor view");
        theWindow = v.window.windowNumber;
        k = (float) v.bounds.size.width / 900.0f;   // all coordinates are for the window at 100 %
        std::cout << "editor " << v.bounds.size.width << "x" << v.bounds.size.height << " " << NSStringFromClass ([v class]).UTF8String << std::endl;
    };
    method_setImplementation (class_getClassMethod ([NSWindow class], @selector (windowNumberAtPoint:belowWindowWithWindowNumber:)), (IMP) windowAtPoint);
    auto snap = [&] (const String& name) { picture (v, out.getChildFile (ver + "-editor-" + name + ".png")); };
    // a synthetic event is sometimes lost (the window is off screen): repeat it until it did something
    auto until = [&] (const String& what, std::function<void()> act, std::function<bool (const MemoryBlock&)> done)
    {
        for (int i = 0; i < 6; ++i) { act(); auto s = h->component(); if (done (s)) return s; std::cout << "    again: " << what << " " << uiText (s) << std::endl; }
        snap ("failed");
        die ("no reaction: " + what); return MemoryBlock();
    };
    auto tap = [&] (float x, float y) { click (v, x * k, y * k); };
    auto value = [&] (int i) { return h->p->getParameters()[i]->getValue(); };
    auto change = [&] (const String& what, int i, std::function<void()> act)   // an event that changes parameter i
    {
        const float before = value (i);
        until (what, act, [&, before, i] (const MemoryBlock&) { return std::abs (value (i) - before) > 1.0e-4f; });
        std::cout << "    " << what << ": " << params[i]->getText (value (i), 100) << std::endl;
    };
    const float y = 22.0f, left = 450.0f - 300.0f, footerY = 540.0f;
    const float undoX = left + 15, redoX = left + 51, abX = left + 109, copyX = left + 156, prevX = left + 214, nextX = left + 534, saveX = left + 578;
    const float promptX = 450.0f + 180 - 20 - 48, promptY = 280.0f - 82 + 20 + 34 + 36 + 18 + 15;
    const float bypassX = 830.0f, deltaX = 733.0f;

    // opened and closed, nothing touched
    fresh(); open(); add ("ui_default"); ed = nullptr;

    // edits with the mouse, then back and forth in the undo history
    fresh(); open();
    auto line = [&] { return 54.0f + 334.0f * (1.0f - value (threshold)) * 90.0f / 96.0f; };   // where the threshold line is
    change ("drag the threshold line", threshold, [&] { drag (v, 300.0f * k, line() * k, -40.0f * k); });
    change ("Strength knob", strength, [&] { drag (v, 450.0f * k, 440.0f * k, -60.0f * k); });
    change ("Release knob", release, [&] { drag (v, 556.0f * k, 449.0f * k, -50.0f * k); });
    change ("Delta", delta, [&] { tap (deltaX, footerY); });
    change ("Bypass", bypass, [&] { tap (bypassX, footerY); });
    change ("Bypass off", bypass, [&] { tap (bypassX, footerY); });
    change ("drag the threshold line", threshold, [&] { drag (v, 300.0f * k, line() * k, 25.0f * k); });
    change ("Strength knob", strength, [&] { drag (v, 450.0f * k, 440.0f * k, 35.0f * k); });
    change ("Threshold knob", threshold, [&] { drag (v, 344.0f * k, 449.0f * k, -18.0f * k); });
    snap ("edited"); add ("edited");
    auto all = [&] { String s; for (int i = 0; i < n - 1; ++i) s << params[i]->getText (value (i), 100) << "  "; return s; };
    std::vector<String> trail { all() };
    auto step = [&] (float x, const String& what)
    {
        const auto before = all();
        until (what, [&] { tap (x, y); }, [&, before] (const MemoryBlock&) { return all() != before; });
        trail.push_back (all());
        std::cout << "    " << what << ": " << trail.back() << std::endl;
    };
    for (int i = 0; i < 4; ++i) step (undoX, "undo");
    for (int i = 0; i < 2; ++i) step (redoX, "redo");
    if (trail[2] != trail[6]) die ("undo and redo meet");
    for (int i = 0; i < 5; ++i) step (undoX, "undo");
    for (int i = 0; i < 4; ++i) step (redoX, "redo");
    if (value (bypass) > 0.5f) die ("undo ends bypassed");
    add ("undo");
    ed = nullptr;

    // display time (the footer's menu is native, so the settings go in as the editor writes them) and window sizes; then the
    // editor is open once and the plug-in saves what it has made of them
    struct Ui { const char* name; double seconds, scale; const char* values; };
    for (const Ui& u : { Ui { "ui_2", 2.0, 1.25, "dense" }, Ui { "ui_8", 8.0, 0.75, "random1" }, Ui { "ui_16", 16.0, 1.5, "learned_stereo" } })
    {
        fresh();
        h->load (edited (state (u.values), [&] (XmlElement& x)
        {
            auto* s = x.getChildByName ("STATE");
            s->setAttribute ("stPresetName", "My Tone"); s->setAttribute ("stPresetIndex", 27);   // a user preset this machine doesn't have
            auto* ui = x.getChildByName ("UI"); if (ui == nullptr) die ("no UI state");
            ui->setAttribute ("displaySeconds", u.seconds); ui->setAttribute ("scale", u.scale);
        }));
        open();
        add (u.name);
        snap (u.name);
        std::cout << "  " << u.name << " " << uiText (states.back().second) << std::endl;
        if (String (u.name) == "ui_2")   // "Save" in the header; Delta and Bypass are on and go into the file
        {
            auto saved = [] { return File::getSpecialLocation (File::userHomeDirectory).findChildFiles (File::findFiles, true, "*.stpreset"); };
            for (int i = 0; i < 12 && saved().isEmpty(); ++i)
            {
                if (i % 4 == 0) { tap (60.0f, 15.0f); tap (saveX, y); pump (300); snap ("save"); }
                tap (promptX, promptY); pump (300);
            }
            if (saved().size() != 1) { snap ("failed"); die (String (saved().size()) + " saved presets"); }
            std::cout << "  saved " << saved()[0].getFullPathName() << std::endl;
            MemoryBlock mb; saved()[0].loadFileAsData (mb); pack ("user.stpreset", mb);
            add ("user_saved");

            // loaded again from the list with Delta and Bypass off: they stay off
            set ("-70", "20", "5");
            until ("next preset", [&] { tap (nextX, y); }, [&] (auto& s) { return stateAttr (s, "stPresetIndex") == "0"; });
            until ("previous preset", [&] { tap (prevX, y); }, [&] (auto& s) { return stateAttr (s, "stPresetName") == "My Tone"; });
            add ("user_reloaded");
            std::cout << "  reloaded: " << all() << std::endl;
            saved()[0].deleteFile();
        }
        ed = nullptr;
    }

    // every factory preset, until the list starts again
    fresh(); open();
    {
        auto next = [&] (int index) { return until ("next preset", [&] { tap (nextX, y); }, [&] (auto& s) { return stateAttr (s, "stPresetIndex") == String (index); }); };
        auto keep = [&] (int index, const MemoryBlock& now)
        {
            states.push_back ({ "preset" + String (index).paddedLeft ('0', 2), now });
            std::cout << "   " << index << " " << stateAttr (now, "stPresetName") << ": " << all() << std::endl;
        };
        keep (0, next (0));
        int numPresets = 1;
        for (;; ++numPresets)
        {
            const auto before = stateAttr (h->component(), "stPresetIndex");
            const auto now = until ("next preset", [&] { tap (nextX, y); }, [&] (auto& s) { return stateAttr (s, "stPresetIndex") != before; });
            const auto index = stateAttr (now, "stPresetIndex");
            if (index == "0") break;
            if (index != String (numPresets)) die ("preset index " + index);
            keep (numPresets, now);
        }
        std::cout << "  " << numPresets << " factory presets" << std::endl;

        // Delta and Bypass are no part of a preset
        h->set (delta, 1.0f); h->set (bypass, 1.0f);
        next (1); next (2); states.push_back ({ "preset_kept", next (3) });
        std::cout << "  kept: " << all() << std::endl;
        h->set (bypass, 0.0f); h->set (delta, 0.0f);

        // A / B: each side its own settings, Delta common to both
        next (4); next (5);
        const float a = value (threshold);
        auto thresholdIs = [&] (float l) { return [&, l] (const MemoryBlock&) { return std::abs (value (threshold) - l) < 2.0e-3f; }; };
        tap (copyX, y);                      // A -> B
        tap (abX, y);                        // B
        h->set (threshold, 0.37f); h->set (release, 0.61f); h->settle();
        until ("A", [&] { tap (abX, y); }, thresholdIs (a));
        h->set (delta, 1.0f);
        add ("ab_a"); std::cout << "  A " << all() << std::endl;
        until ("B", [&] { tap (abX, y); }, thresholdIs (0.37f));
        std::cout << "  B " << all() << std::endl;
        h->set (delta, 0.0f);
        add ("ab_b");
        ed = nullptr;
    }

    // ---- the whole range: every parameter at fixed normalised points
    fresh();
    for (float pt : pts)
    {
        for (int i = 0; i < n - 1; ++i) h->set (i, pt);
        add ("sweep" + String (roundToInt (pt * 100.0f)).paddedLeft ('0', 3));
    }

    // ---- AU: what the same version exposes to Logic
    auto comp = registerAu (au);
    std::vector<AudioUnitParameterID> auList; { Au a (comp); auList = a.list(); }
    std::map<String, String> idOfHash;
    for (auto& [id, plain] : defaultPlain) idOfHash[String ((uint32) (id.hashCode() & 0x7fffffff))] = id;
    std::cout << "AU params " << auList.size() << ", ids in state " << idOfHash.size() << std::endl;

    // ---- what the old plug-in itself reads back from each state, in a fresh instance (VST3 and AU must agree)
    std::vector<std::vector<float>> reload; std::vector<int> latency;
    for (auto& [name, mb] : states)
    {
        Host f (vst3); f.load (mb);
        reload.push_back (f.values()); latency.push_back (f.p->getLatencySamples());
        Au g (comp); g.load (mb); pump (60);
        int bad = 0; double worst = 0;
        for (int i = 0; i < n - 1; ++i)
        {
            const int s = steps (i);
            const float av = g.get ((UInt32) hostIds[i].getLargeIntValue()) / (s > 1 ? (float) (s - 1) : 1.0f);
            const double d = std::abs (av - reload.back()[(size_t) i]); worst = jmax (worst, d); if (d > 1.0e-6) ++bad;
        }
        const auto auState = g.state();
        std::cout << "  " << name << ": " << mb.getSize() << " bytes, latency " << latency.back() << " (AU " << roundToInt (g.latencySeconds() * 48000.0) << "), AU vs VST3 " << bad << " differ (max " << worst
                  << "), re-saved identical " << (innerXml (f.component()) == innerXml (mb)) << ", AU chunk = VST3 chunk " << (innerXml (auState) == innerXml (f.component())) << std::endl;
        pack (name + ".vst3", mb);
        pack (name + ".au", auState);
    }
    {
        const auto f = out.getChildFile ("sessions-" + ver + ".zip"); f.deleteFile();
        FileOutputStream o (f); if (! sessions.writeToStream (o, nullptr)) die ("zip");
    }

    // ---- tables
    String t, typed ("param_id,text,value\n");
    t << "index,vst3_id,param_id,name,default,steps,label,automatable";
    for (float pt : pts) t << ",text_" << String (roundToInt (pt * 100.0f));
    for (auto& s : states) t << "," << s.first;
    t << ",choices\n";
    for (int i = 0; i < n; ++i)
    {
        auto* q = params[i];
        const auto id = idOfHash.count (hostIds[i]) ? idOfHash[hostIds[i]] : String ("-");
        t << i << "," << hostIds[i] << "," << id << "," << csv (q->getName (200)) << "," << String (q->getDefaultValue(), 9) << "," << steps (i)
          << "," << csv (q->getLabel()) << "," << (q->isAutomatable() ? 1 : 0);
        for (float pt : pts) t << "," << csv (q->getText (pt, 200));
        for (auto& r : reload) t << "," << String (r[(size_t) i], 9);
        StringArray choices;
        for (int c = 0; c < steps (i); ++c) choices.add (q->getText ((float) c / (float) (steps (i) - 1), 200));
        t << "," << csv (choices.joinIntoString ("|")) << "\n";
        if (id == "-") continue;
        auto type = [&] (const String& text) { typed << id << "," << csv (text) << "," << String (q->getValueForText (text), 9) << "\n"; };
        for (float pt : pts) type (q->getText (pt, 200));   // the plug-in's own texts typed back in
        for (auto* text : compat::typedTexts()) type (text);
    }
    write (out.getChildFile ("released-params.csv.gz"), t);
    write (out.getChildFile ("released-typed.csv.gz"), typed);

    // ---- reference audio: each in an instance of its own, twice, and through the AU
    String m;
    m << "uid," << h->uid << "\nname," << csv (h->desc.name) << "\nmanufacturer," << csv (h->desc.manufacturerName) << "\n";
    for (auto& [what, path] : { std::pair { "vst3", vst3 }, std::pair { "au", au } })   // which binary this was
    {
        MemoryBlock mb; File (path).getChildFile ("Contents/MacOS/ST DN").loadFileAsData (mb);
        m << "binary_" << what << "," << (int) mb.getSize() << "," << String::toHexString ((int) compat::hashOf (mb.getData(), mb.getSize())) << "\n";
    }
    for (size_t i = 0; i < states.size(); ++i) m << "latency_" << states[i].first << "," << latency[i] << "\n";
    m << "au_parameter_list"; for (auto id : auList) m << "," << String ((uint32) id); m << "\n";
    MemoryOutputStream samples;
    for (auto& s : compat::renderSpecs())
    {
        const auto mb = state (s.state);
        compat::Rendered r[3]; int lat = 0; String profile[2];
        for (int i = 0; i < 2; ++i)
        {
            Host f (vst3, s.rate, s.block, s.channels, ! s.cold);
            if (s.cold) { f.restore (mb); f.p->prepareToPlay (s.rate, s.block); r[i] = f.play (s); }
            else        { f.load (mb); r[i] = f.render (s); }
            lat = f.p->getLatencySamples();
            profile[i] = uiAttr (f.stateNow(), "noiseProfile");
            if (i == 1 && ! s.cold) { f.load (mb); r[2] = f.render (s); }
        }
        std::cout << "  render " << s.name << ": two instances identical " << (r[0].hashes == r[1].hashes && profile[0] == profile[1]);
        if (! s.cold) std::cout << ", session loaded again and played identical " << (r[1].hashes == r[2].hashes);
        std::cout << ", peak " << r[0].peak << ", latency " << lat;
        if (! s.automation && ! s.cold && s.channels == 2 && s.block == 512 && s.rate == 48000.0)
        {
            Au g (comp); g.silence (2); g.load (mb); g.silence (2); pump (60); g.silence (4); pump (40); g.silence (2);
            std::cout << ", AU identical " << (g.render (s).hashes == r[0].hashes);
        }
        std::cout << ", profile " << profile[0] << std::endl;
        m << "render," << s.name << "," << lat << "," << String::toHexString ((int) r[0].input) << "," << csv (profile[0]);
        for (auto x : r[0].hashes) m << "," << String::toHexString ((int) x);
        m << "\n";
        samples.write (r[0].kept.data(), r[0].kept.size() * 4);
    }
    write (out.getChildFile ("released-renders.f32.gz"), samples.getMemoryBlock());
    write (out.getChildFile ("released-host.csv.gz"), m);
    std::cout << "done" << std::endl;
    h = nullptr;
    _exit (0);
}
