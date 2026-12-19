// Sessions, presets and automation of the released version must come back unchanged: loads what the real 0.1.0 binary saved
// (tests/fixtures, see the README there) and compares every parameter, the editor's state, the learned noise, the latency
// and the sound. What this build saves must look the same as what 0.1.0 saved.
//   StDnPluginTests --state-compat
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "StateFixtures.h"
#include <st_shell/testing/st_test_app.h>
#include "StateCompatShared.h"
#if JUCE_MAC
 #include <AudioToolbox/AudioToolbox.h>
 #include <dlfcn.h>
 #pragma clang diagnostic ignored "-Wnullable-to-nonnull-conversion"   // AudioToolbox C API in tests
#endif

int runStateCompat (int& numChecks);

namespace
{
// The references come from the released arm64 binary. An optimised arm64 Mac build runs the same arithmetic, so there
// everything is compared exactly. Other CPUs round differently (libm, fused multiply-add).
#if JUCE_MAC && JUCE_ARM && ! JUCE_DEBUG
constexpr bool sameArithmetic = true;
#else
constexpr bool sameArithmetic = false;
#endif

// Normalised values of a session loaded into a new instance. The table has 9 decimals: 6e-10 is its rounding, i.e. the same float.
// Elsewhere the logarithmic range may differ in the last bits: 1e-6 is a few of those, far below any parameter's smallest step.
constexpr double kValueTolerance = sameArithmetic ? 6.0e-10 : 1.0e-6;
// After a second trip (loaded over another session, saved and loaded again, presets): sessions hold plain values, and plain ->
// normalised -> plain can move the last bit or two (6e-8 each). The released version does the same; testOldBinary compares
// that bit for bit.
constexpr double kReloadTolerance = sameArithmetic ? 2.0e-7 : 1.0e-6;
// Plain values after another trip through the normalised float (24 bits), relative to the value (or to the range, around 0).
constexpr double kPlainTolerance = 2.0e-6;
// Sound on other CPUs only: RMS of the difference relative to the RMS of the reference, for each kept piece on its own (they
// are 60 dB apart). This engine built for arm64 without fused multiply-add (as on other CPUs) is -128 dB off at most.
constexpr double kSoundToleranceDb = -90.0;
constexpr double kQuietest = 1.0e-7;   // ... but nothing below -140 dBFS counts

const char* const released = "0.1.0";
constexpr int numParameters = 5, numStates = 48, numPresets = 11;

int checks = 0, failures = 0, comparisons = 0;
void check (bool ok, const juce::String& what)
{
    ++checks;
    if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; }
}

/** Many comparisons of one kind as one check: reports how many failed and the first few. */
struct Tally
{
    juce::String what;
    int count = 0, bad = 0;
    juce::StringArray examples;
    double worst = 0.0;

    explicit Tally (const juce::String& w) : what (w) {}
    ~Tally()
    {
        comparisons += count;
        check (bad == 0 && count > 0, what + ": " + juce::String (bad) + " of " + juce::String (count) + " wrong. " + examples.joinIntoString ("; "));
    }
    void add (bool ok, const juce::String& example)
    {
        ++count;
        if (! ok) { ++bad; if (examples.size() < 6) examples.add (example); }
    }
    void isNear (double got, double expected, double tolerance, const juce::String& name)
    {
        const double d = std::abs (got - expected);
        worst = juce::jmax (worst, d);
        add (d <= tolerance, name + " = " + juce::String (got, 9) + ", was " + juce::String (expected, 9));
    }
};

/** A fixture file (embedded, so the tool runs anywhere). */
juce::MemoryBlock embedded (const juce::String& fileName)
{
    juce::MemoryBlock mb;
    for (int i = 0; i < StateFixtures::namedResourceListSize; ++i)
        if (fileName == StateFixtures::originalFilenames[i])
        {
            int size = 0;
            const char* data = StateFixtures::getNamedResource (StateFixtures::namedResourceList[i], size);
            mb.append (data, (size_t) size);
        }
    check (! mb.isEmpty(), "fixture " + fileName + " is there");
    return mb;
}

/** A released-* table or the samples, unpacked. */
juce::MemoryBlock table (const juce::String& fileName)
{
    const auto packed = embedded ("released-" + fileName + ".gz");
    juce::MemoryInputStream in (packed, false);
    juce::GZIPDecompressorInputStream z (&in, false, juce::GZIPDecompressorInputStream::gzipFormat);
    juce::MemoryBlock mb;
    z.readIntoMemoryBlock (mb);
    return mb;
}

/** A file saved by a released version: "<state>.vst3" / "<state>.au" (what the host stores) or "<name>.stpreset". */
const juce::MemoryBlock& saved (const juce::String& version, const juce::String& fileName)
{
    static std::map<juce::String, std::map<juce::String, juce::MemoryBlock>> all;
    auto& files = all[version];
    if (files.empty())
    {
        const auto packed = embedded ("sessions-" + version + ".zip");
        juce::MemoryInputStream in (packed, false);
        juce::ZipFile zip (in);
        for (int i = 0; i < zip.getNumEntries(); ++i)
            if (const std::unique_ptr<juce::InputStream> s { zip.createStreamForEntry (i) }) s->readIntoMemoryBlock (files[zip.getEntry (i)->filename]);
    }
    check (files.count (fileName) == 1 && ! files[fileName].isEmpty(), version + " fixture " + fileName + " is there");
    return files[fileName];
}
const juce::MemoryBlock& session (const juce::String& version, const juce::String& state) { return saved (version, state + ".vst3"); }

juce::StringArray csvRow (const juce::String& line)
{
    juce::StringArray a;
    juce::String cell;
    bool quoted = false;
    for (auto t = line.getCharPointer(); ! t.isEmpty();)
    {
        const auto c = t.getAndAdvance();
        if (c == '"' && quoted && *t == '"') { cell << '"'; ++t; }
        else if (c == '"') quoted = ! quoted;
        else if (c == ',' && ! quoted) { a.add (cell); cell.clear(); }
        else cell << juce::String::charToString (c);
    }
    a.add (cell);
    return a;
}
juce::StringArray csvLines (const juce::String& file)
{
    auto lines = juce::StringArray::fromLines (table (file).toString());
    lines.removeEmptyStrings();
    return lines;
}

/** What the released plug-in told its host. */
struct Released
{
    struct Param
    {
        juce::String id, name, label, choices;
        juce::uint32 hostId = 0;
        double def = 0.0;
        int steps = 0;
        bool automatable = true;
        std::map<int, juce::String> text;                        // percent of the range -> host text
        std::vector<std::pair<juce::String, double>> typed;      // text typed in -> value
        std::map<juce::String, double> values;                   // state -> normalised value the old plug-in had after loading it
    };
    struct Render { int latency = 0; juce::uint32 input = 0; juce::String profile; std::vector<juce::uint32> hashes; };

    std::vector<Param> params;                       // in host order (without the VST3 wrapper's own bypass)
    juce::StringArray states;
    std::map<juce::String, Render> renders;
    std::map<juce::String, int> latency;             // per state, at 48 kHz
    std::vector<juce::uint32> auList;
    int auSize = 0;                                  // the AU's binary: how testOldBinary recognises it
    juce::uint32 auHash = 0;

    Released()
    {
        const auto lines = csvLines ("params.csv");
        const auto head = csvRow (lines[0]);
        for (int i = head.indexOf ("default", false, head.indexOf ("automatable")); i < head.indexOf ("choices"); ++i) states.add (head[i]);
        for (int l = 1; l < lines.size(); ++l)
        {
            const auto c = csvRow (lines[l]);
            check (c.size() == head.size(), "row " + juce::String (l) + " of the parameter table");
            if (c.size() != head.size()) continue;
            auto at = [&] (const juce::String& column) { return c[head.indexOf (column)]; };
            if (at ("param_id") == "-") continue;
            Param p;
            p.id = at ("param_id");
            p.name = at ("name");
            p.label = at ("label");
            p.choices = at ("choices");
            p.hostId = (juce::uint32) at ("vst3_id").getLargeIntValue();
            p.def = at ("default").getDoubleValue();
            p.steps = at ("steps").getIntValue();
            p.automatable = at ("automatable") == "1";
            for (int i = 0; i < head.size(); ++i)
                if (head[i].startsWith ("text_")) p.text[head[i].substring (5).getIntValue()] = c[i];
            // ("default" is there twice: the default column, then the state of that name)
            for (int i = 0; i < states.size(); ++i) p.values[states[i]] = c[head.indexOf ("choices") - states.size() + i].getDoubleValue();
            params.push_back (p);
        }
        for (auto& line : csvLines ("typed.csv"))
        {
            const auto c = csvRow (line);
            for (auto& p : params) if (p.id == c[0]) p.typed.push_back ({ c[1], c[2].getDoubleValue() });
        }
        for (auto& line : csvLines ("host.csv"))
        {
            const auto c = csvRow (line);
            if (c[0].startsWith ("latency_")) latency[c[0].substring (8)] = c[1].getIntValue();
            if (c[0] == "binary_au") { auSize = c[1].getIntValue(); auHash = (juce::uint32) c[2].getHexValue32(); }
            if (c[0] == "au_parameter_list") for (int i = 1; i < c.size(); ++i) auList.push_back ((juce::uint32) c[i].getLargeIntValue());
            if (c[0] == "render")
            {
                auto& r = renders[c[1]];
                r.latency = c[2].getIntValue();
                r.input = (juce::uint32) c[3].getHexValue32();
                r.profile = c[4];
                for (int i = 5; i < c.size(); ++i) r.hashes.push_back ((juce::uint32) c[i].getHexValue32());
            }
        }
        check ((int) params.size() == numParameters && (int) auList.size() == numParameters, "the released table has all parameters");
        check (states.size() == numStates && (int) latency.size() == numStates, "the released table has all states: " + juce::String (states.size()));
        check (renders.size() == compat::renderSpecs().size(), "all reference renders are there");
        for (auto& p : params) check (p.typed.size() == p.text.size() + compat::typedTexts().size(), p.id + ": all typed texts are there");
    }
};

juce::RangedAudioParameter* ranged (juce::AudioProcessorParameter* p) { return dynamic_cast<juce::RangedAudioParameter*> (p); }
int stepsOf (const juce::AudioProcessorParameter& p) { return p.isDiscrete() ? p.getNumSteps() : 0; }   // what hosts are told

/** Host-side ID of a parameter, as the JUCE VST3 and AU wrappers make it. */
juce::uint32 hostIdOf (const juce::String& paramId) { return (juce::uint32) paramId.hashCode() & 0x7fffffffu; }

void load (StDnProcessor& p, const juce::MemoryBlock& mb) { p.setStateInformation (mb.getData(), (int) mb.getSize()); }

juce::MemoryBlock save (StDnProcessor& p)
{
    juce::MemoryBlock mb;
    p.getStateInformation (mb);
    return mb;
}

/** What is in a saved state. */
struct Saved
{
    std::map<juce::String, double> plain;                  // parameters
    std::map<juce::String, juce::String> ui;               // editor state and the learned noise
    juce::String presetName, presetIndex, version, stateXml;
    std::unique_ptr<juce::XmlElement> xml;

    explicit Saved (const juce::MemoryBlock& mb) : xml (juce::AudioProcessor::getXmlFromBinary (mb.getData(), (int) mb.getSize()))
    {
        if (xml == nullptr) return;
        version = xml->getStringAttribute ("version");
        if (auto* s = xml->getChildByName ("STATE"))
        {
            stateXml = s->toString();
            presetName = s->getStringAttribute ("stPresetName");
            presetIndex = s->getStringAttribute ("stPresetIndex");
            for (auto* e : s->getChildWithTagNameIterator ("PARAM")) plain[e->getStringAttribute ("id")] = e->getDoubleAttribute ("value");
        }
        if (auto* u = xml->getChildByName ("UI"))
            for (int i = 0; i < u->getNumAttributes(); ++i) ui[u->getAttributeName (i)] = u->getAttributeValue (i);
    }
    double seconds() const { const auto it = ui.find ("displaySeconds"); return it == ui.end() ? 4.0 : it->second.getDoubleValue(); }
    double scale() const { const auto it = ui.find ("scale"); return it == ui.end() ? 1.0 : it->second.getDoubleValue(); }
};

/** The editor's settings and the learned noise are as in the old session, under the same names. */
void expectUi (const juce::ValueTree& ui, const Saved& old, const juce::String& what)
{
    Tally t (what + ": editor state");
    for (auto& [name, value] : old.ui)
    {
        const auto now = ui.getProperty (name).toString();
        if (name == "noiseProfile") { t.add (ui.hasProperty (name) && now == value, name + " = " + now + ", was " + value); continue; }
        // the window snaps to whole points; the rest are round numbers
        const double tolerance = name == "scale" ? 1.0e-3 : 1.0e-6;
        t.add (ui.hasProperty (name) && std::abs (now.getDoubleValue() - value.getDoubleValue()) < tolerance, name + " = " + now + ", was " + value);
    }
    if (t.count == 0) t.add (false, "no editor state in the old session");
}

void expectValues (StDnProcessor& p, const Released& rel, const juce::String& state, const juce::String& what,
                   double tolerance = kReloadTolerance, const juce::StringArray& except = {})
{
    Tally t (what);
    for (auto& r : rel.params)
    {
        if (except.contains (r.id)) continue;
        if (auto* q = p.apvts.getParameter (r.id)) t.isNear (q->getValue(), r.values.at (state), tolerance, r.id);
        else t.add (false, r.id + " is gone");
    }
}

double plainTolerance (double value, const juce::RangedAudioParameter& q)
{
    const auto& range = q.getNormalisableRange();
    const bool aroundZero = range.start <= 0.0f;
    return kPlainTolerance * juce::jmax (std::abs (value), aroundZero ? (double) (range.end - range.start) : 0.0);
}

/** The same XML: elements, attributes and their order, and what is in them. Only the plug-in's version may differ; numbers may
    be off by the last bit of a second trip. */
void expectFormat (const juce::MemoryBlock& nowBlob, const juce::MemoryBlock& oldBlob, const juce::String& what)
{
    const Saved now (nowBlob), old (oldBlob);
    Tally t (what + ": saved in the released format");
    const std::function<void (const juce::XmlElement&, const juce::XmlElement&)> compare = [&] (const juce::XmlElement& a, const juce::XmlElement& b)
    {
        const auto name = b.getTagName() + (b.hasAttribute ("id") ? " " + b.getStringAttribute ("id") : juce::String());
        t.add (a.getTagName() == b.getTagName(), "<" + a.getTagName() + ">, was <" + name + ">");
        t.add (a.getNumAttributes() == b.getNumAttributes(), name + " has " + juce::String (a.getNumAttributes()) + " attributes, had " + juce::String (b.getNumAttributes()));
        for (int i = 0; i < juce::jmin (a.getNumAttributes(), b.getNumAttributes()); ++i)
        {
            const auto key = b.getAttributeName (i), x = a.getAttributeValue (i), y = b.getAttributeValue (i);
            t.add (a.getAttributeName (i) == key, name + ": " + a.getAttributeName (i) + ", was " + key);
            if (key == "version" || x == y) continue;
            const bool number = key == "value" || key == "scale";
            t.add (number && std::abs (x.getDoubleValue() - y.getDoubleValue()) <= kPlainTolerance * juce::jmax (1.0, std::abs (y.getDoubleValue())), name + ": " + key + " = " + x + ", was " + y);
        }
        t.add (a.getNumChildElements() == b.getNumChildElements(), name + " has " + juce::String (a.getNumChildElements()) + " children, had " + juce::String (b.getNumChildElements()));
        for (int i = 0; i < juce::jmin (a.getNumChildElements(), b.getNumChildElements()); ++i) compare (*a.getChildElement (i), *b.getChildElement (i));
    };
    if (now.xml == nullptr || old.xml == nullptr) t.add (false, "not readable");
    else compare (*now.xml, *old.xml);
}

/** A button that shows this text, anywhere in the window. */
bool findButton (juce::Component& c, const juce::String& text)
{
    if (auto* b = dynamic_cast<juce::Button*> (&c)) if (b->getButtonText().trim() == text) return true;
    for (auto* child : c.getChildren()) if (findButton (*child, text)) return true;
    return false;
}

void draw (juce::AudioProcessorEditor& ed)
{
    juce::Image img (juce::Image::ARGB, juce::jlimit (1, 4000, ed.getWidth()), juce::jlimit (1, 4000, ed.getHeight()), true);
    juce::Graphics g (img);
    ed.paintEntireComponent (g, true);
}

/** Opens the editor the way a host does (at the session's size), draws it, lets it run, draws it again. Nothing may change:
    not the saved parameters (to the last digit), not the undo history. Then it closes again. */
void openEditor (StDnProcessor& p, const juce::String& what)
{
    const Saved before (save (p));
    const bool undoBefore = p.undoManager.canUndo();
    {
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        check (ed->getWidth() == juce::roundToInt (900.0 * before.scale()) && ed->getHeight() == juce::roundToInt (560.0 * before.scale()),
               what + ": the window is as large as in the session (" + juce::String (ed->getWidth()) + " x " + juce::String (ed->getHeight()) + ")");
        for (int i = 0; i < 2; ++i) { draw (*ed); st::pumpMessages (0.02); }
        check (findButton (*ed, juce::String ((int) before.seconds()) + " s"), what + ": the window shows the session's display time, " + juce::String ((int) before.seconds()) + " s");
    }
    const Saved after (save (p));
    check (after.stateXml == before.stateXml, what + ": opening the editor leaves the saved parameters as they are");
    check (p.undoManager.canUndo() == undoBefore, what + ": opening the editor adds nothing to undo");
    Tally t (what + ": the editor adds nothing unknown to the session");
    for (auto& [name, value] : after.ui) t.add (name == "noiseProfile" || name == "displaySeconds" || name == "scale", name);
    for (auto& [name, value] : before.ui) t.add (after.ui.count (name) == 1, name + " is gone");
}

void prepare (StDnProcessor& p, double rate = 48000.0, int block = 512, int channels = 2)
{
    juce::AudioProcessor::BusesLayout layout;
    layout.inputBuses.add (juce::AudioChannelSet::canonicalChannelSet (channels));
    layout.outputBuses.add (juce::AudioChannelSet::canonicalChannelSet (channels));
    check (p.setBusesLayout (layout) && p.getTotalNumInputChannels() == channels, "channels " + juce::String (channels));
    p.setRateAndBufferSizeDetails (rate, block);
    p.prepareToPlay (rate, block);
}

//==============================================================================
/** What hosts key automation on: IDs, order, names, steps, defaults, texts. */
void testParameters (const Released& rel)
{
    std::cout << "  parameters\n";
    check (JucePlugin_ManufacturerCode == 0x53744175 && JucePlugin_PluginCode == 0x5374646e && JucePlugin_IsSynth == 0,
           "plug-in identity ('Stdn' 'StAu', an effect): hosts find the plug-in of an old session by it");
    check (juce::String (JucePlugin_Name) == "ST DN" && juce::String (JucePlugin_Manufacturer) == "Stokarski Studios", "plug-in and company name (also the preset folder)");

    StDnProcessor p;
    check (p.getBusCount (true) == 1 && p.getBusCount (false) == 1, "one input and one output");
    check (p.getBypassParameter() == nullptr, "Bypass stays an ordinary parameter for the host");
    const auto& params = p.getParameters();
    check (params.size() == (int) rel.params.size(), juce::String (rel.params.size()) + " parameters, now " + juce::String (params.size()));
    Tally order ("same parameters at the same index"), names ("parameter names"), steps ("number of steps"), defaults ("defaults"),
          text ("text at fixed points of the range"), typed ("text typed in"), choices ("choices"), hostIds ("host IDs (VST3 / AU automation)"),
          labels ("units"), automatable ("automatable");
    for (size_t i = 0; i < rel.params.size(); ++i)
    {
        const auto& r = rel.params[i];
        auto* q = (int) i < params.size() ? ranged (params[(int) i]) : nullptr;
        order.add (q != nullptr && q->paramID == r.id, r.id + " -> " + (q != nullptr ? q->paramID : juce::String ("nothing")));
        q = p.apvts.getParameter (r.id);   // the rest by ID, so that one moved parameter isn't many errors
        hostIds.add (q != nullptr && hostIdOf (q->paramID) == r.hostId, r.id);
        if (q == nullptr) continue;
        names.add (q->getName (200) == r.name, r.id + " \"" + q->getName (200) + "\", was \"" + r.name + "\"");
        labels.add (q->getLabel() == r.label, r.id);
        automatable.add (q->isAutomatable() == r.automatable, r.id);
        steps.add (stepsOf (*q) == r.steps, r.id + " has " + juce::String (stepsOf (*q)) + ", had " + juce::String (r.steps));
        defaults.isNear (q->getDefaultValue(), r.def, kValueTolerance, r.id);
        for (auto& [percent, t] : r.text)
            text.add (q->getText ((float) percent * 0.01f, 200) == t, r.id + " at " + juce::String (percent) + "%: " + q->getText ((float) percent * 0.01f, 200) + ", was " + t);
        for (auto& [t, value] : r.typed) typed.isNear (q->getValueForText (t), value, kValueTolerance, r.id + " \"" + t + "\"");
        if (r.steps > 0)
        {
            juce::StringArray c;
            for (int k = 0; k < stepsOf (*q); ++k) c.add (q->getText ((float) k / (float) juce::jmax (1, stepsOf (*q) - 1), 200));
            choices.add (c.joinIntoString ("|") == r.choices, r.id + ": " + c.joinIntoString ("|"));
        }
    }

    // Logic's parameter list is sorted by version hint, then ID
    struct Entry { juce::uint32 id; int hint; };
    std::vector<Entry> au;
    for (auto* q : params) au.push_back ({ hostIdOf (ranged (q)->paramID), q->getVersionHint() });
    std::sort (au.begin(), au.end(), [] (auto a, auto b) { return a.hint != b.hint ? a.hint < b.hint : a.id < b.id; });
    Tally list ("the AU's parameter list is the released one");
    for (size_t i = 0; i < rel.auList.size(); ++i)
        list.add (i < au.size() && au[i].id == rel.auList[i], "position " + juce::String ((int) i));
}

/** Normalised -> plain over the whole range: the sweep states hold the plain value of every parameter at each point. */
void testRanges (const Released& rel)
{
    std::cout << "  ranges\n";
    StDnProcessor p;
    Tally t ("plain values across the range");
    for (int percent : { 0, 10, 25, 50, 75, 90, 100 })
    {
        const auto old = Saved (session (released, "sweep" + juce::String (percent).paddedLeft ('0', 3))).plain;
        for (auto& r : rel.params)
        {
            auto* q = p.apvts.getParameter (r.id);
            const auto it = old.find (r.id);
            if (q == nullptr || it == old.end()) { t.add (false, r.id + " missing"); continue; }
            t.isNear (q->convertFrom0to1 ((float) percent * 0.01f), it->second, plainTolerance (it->second, *q), r.id + " at " + juce::String (percent) + "%");
        }
    }
    std::cout << "    " << t.count << " points, largest difference " << t.worst << "\n";
}

/** Every saved state, the way hosts restore it: into a running instance or before playback is set up; then the editor opens. */
void testStates (const Released& rel)
{
    std::cout << "  states\n";
    double worstPlain = 0.0;
    auto expectPlain = [&worstPlain] (StDnProcessor& p, const Saved& old, const juce::String& what)
    {
        Tally t (what);
        for (auto& [id, plain] : old.plain)
            if (auto* q = p.apvts.getParameter (id)) t.isNear (q->convertFrom0to1 (q->getValue()), plain, plainTolerance (plain, *q), id);
        worstPlain = juce::jmax (worstPlain, t.worst);
    };

    {
        StDnProcessor p;   // a new instance saves what a new instance of the old version saved
        expectFormat (save (p), session (released, "default"), "new instance");
    }
    for (auto& s : rel.states)
    {
        const auto& blob = session (released, s);
        const Saved old (blob);
        check (old.version == released && (int) old.plain.size() == numParameters, s + " is a session of that version");

        StDnProcessor p;
        prepare (p);
        load (p, blob);
        expectValues (p, rel, s, s + " loads with the old values", kValueTolerance);
        expectUi (p.uiState, old, s);
        st::pumpMessages (0.01);   // stateRestored
        check (! p.undoManager.canUndo(), s + ": nothing to undo in a session just opened");
        check (p.getLatencySamples() == rel.latency.at (s), s + " latency " + juce::String (p.getLatencySamples()) + ", was " + juce::String (rel.latency.at (s)));
        expectPlain (p, old, s + " plain values");
        const auto again = save (p);
        expectFormat (again, blob, s);

        // opening the editor must not touch any of it
        openEditor (p, s);
        expectValues (p, rel, s, s + " unchanged after the editor was open", kValueTolerance);
        expectUi (p.uiState, old, s + " after the editor was open");
        check (p.getLatencySamples() == rel.latency.at (s), s + " latency after the editor was open");

        // save -> load -> save
        StDnProcessor q;
        load (q, again);   // before prepareToPlay this time
        prepare (q);
        st::pumpMessages (0.005);
        expectValues (q, rel, s, s + " after another save and load");
        expectUi (q.uiState, old, s + " after another save and load");
        expectPlain (q, old, s + " plain values after another save and load");
        check (q.getLatencySamples() == rel.latency.at (s), s + " latency when loaded before playback");
        expectFormat (save (q), blob, s + " after another save and load");

        // what the AU saved
        StDnProcessor au;
        const auto& auBlob = saved (released, s + ".au");
        load (au, auBlob);
        check (Saved (auBlob).version == released, s + " (AU) is a session of that version");
        expectValues (au, rel, s, s + " (AU) loads with the old values");
        expectUi (au.uiState, old, s + " (AU)");
        expectFormat (save (au), auBlob, s + " (AU)");
        st::pumpMessages (0.005);
    }
    std::cout << "    largest plain difference to the session files " << worstPlain << "\n";

    // one instance, one session after another: nothing of the previous one stays
    {
        StDnProcessor p;
        prepare (p);
        for (auto* s : { "dense", "learned_mono", "sweep100", "learned_stereo", "dense_audible", "ui_2", "random5", "default" })
        {
            load (p, session (released, s));
            st::pumpMessages (0.01);
            expectValues (p, rel, s, juce::String (s) + " loaded over another session");
            expectUi (p.uiState, Saved (session (released, s)), juce::String (s) + " loaded over another session");
        }
    }

    // the window's own settings: saved under the old names
    {
        StDnProcessor p;
        load (p, session (released, "default"));
        st::pumpMessages (0.01);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        draw (*ed);
        expectFormat (save (p), session (released, "ui_default"), "default with the editor open");

        const std::function<stdn::FooterBar* (juce::Component&)> find = [&] (juce::Component& c) -> stdn::FooterBar*
        {
            if (auto* f = dynamic_cast<stdn::FooterBar*> (&c)) return f;
            for (auto* child : c.getChildren()) if (auto* f = find (*child)) return f;
            return nullptr;
        };
        auto* footer = find (*ed);
        check (footer != nullptr && footer->onSecondsChanged != nullptr, "the footer's Time menu");
        if (footer != nullptr && footer->onSecondsChanged != nullptr) footer->onSecondsChanged (8.0f);   // what its menu does
        ed->setSize (1125, 700);
        ed = nullptr;
        const Saved now (save (p));
        check (now.ui.count ("displaySeconds") == 1 && juce::exactlyEqual (now.ui.at ("displaySeconds").getDoubleValue(), 8.0), "a changed display time is saved as displaySeconds");
        check (now.ui.count ("scale") == 1 && juce::exactlyEqual (now.ui.at ("scale").getDoubleValue(), 1.25), "a changed window size is saved as scale");
    }

    // the fixtures have what they stand for
    const auto differs = [&] (const Released::Param& r, const char* state) { return std::abs (r.values.at (state) - r.def) > 1.0e-4; };
    check (std::all_of (rel.params.begin(), rel.params.end(), [&] (auto& r) { return differs (r, "dense"); }), "the dense session leaves nothing at its default");
    check (Saved (session (released, "ui_2")).seconds() < 2.1 && Saved (session (released, "ui_16")).seconds() > 15.9 && Saved (session (released, "ui_8")).scale() < 0.76, "sessions with other window settings");
    const auto profile = [] (const char* state) { return Saved (session (released, state)).ui.at ("noiseProfile"); };
    check (profile ("default").isEmpty() && ! profile ("learned_stereo").endsWithChar ('|') && profile ("learned_mono").endsWithChar ('|'), "sessions with no, one and two channels of learned noise");
    check (Saved (session (released, "undo")).plain != Saved (session (released, "edited")).plain, "the session after undo differs from the one before");
}

/** The preset of a session, a user preset saved by the old version, factory presets, A / B. */
void testPresets (const Released& rel)
{
    std::cout << "  presets\n";
    auto value = [] (StDnProcessor& p, const char* id) { return (double) p.param (id).getValue(); };
    StDnProcessor p;
    check ((int) p.presets.getPresets().size() >= numPresets && (int) std::count_if (p.presets.getPresets().begin(), p.presets.getPresets().end(), [] (auto& x) { return x.isFactory; }) == numPresets,
           juce::String (numPresets) + " factory presets");
    for (int i = 0; i < numPresets; ++i)   // same place, same name, same values; Delta and Bypass are no part of them
    {
        const auto state = "preset" + juce::String (i).paddedLeft ('0', 2);
        const Saved old (session (released, state));
        check (old.presetIndex == juce::String (i), state + " fixture");
        load (p, session (released, "dense"));   // both are on there
        st::pumpMessages (0.005);
        const auto& list = p.presets.getPresets();
        const bool there = i < (int) list.size() && list[(size_t) i].isFactory && list[(size_t) i].name == old.presetName;
        check (there, "factory preset " + juce::String (i) + " is " + old.presetName);
        if (! there || ! p.presets.loadPreset (i)) continue;
        expectValues (p, rel, state, "factory preset " + old.presetName, kReloadTolerance, { "delta", "bypass" });
        check (value (p, "delta") > 0.5 && value (p, "bypass") > 0.5, old.presetName + " leaves Delta and Bypass alone");
        const Saved now (save (p));
        check (now.presetName == old.presetName && now.presetIndex == old.presetIndex, old.presetName + " is remembered in the session");

        StDnProcessor q;   // an old session that used it finds it again
        load (q, session (released, state));
        st::pumpMessages (0.005);
        check (q.presets.getCurrentIndex() == i || list[(size_t) juce::jmax (0, q.presets.getCurrentIndex())].name == old.presetName, old.presetName + " is the current preset of an old session");
        check (q.presets.getCurrentName() == old.presetName && ! q.presets.isModified(), old.presetName + " is shown, unmodified");
    }
    check (p.presets.loadPreset (3), "preset 3");
    expectValues (p, rel, "preset_kept", "a preset loaded with Delta and Bypass on, as in the released version");

    // A / B, the steps of the capture
    {
        StDnProcessor q;
        q.presets.loadPreset (5);
        q.ab.copyActiveToOther();
        q.ab.toggle();
        q.param ("threshold").setValueNotifyingHost (0.37f);
        q.param ("release").setValueNotifyingHost (0.61f);
        q.ab.toggle();
        q.param ("delta").setValueNotifyingHost (1.0f);
        expectValues (q, rel, "ab_a", "A, with Delta on");
        q.ab.toggle();
        check (value (q, "delta") > 0.5, "Delta is common to A and B");
        q.param ("delta").setValueNotifyingHost (0.0f);
        expectValues (q, rel, "ab_b", "B");
    }

    // a user preset. It was saved with Delta and Bypass on and loads without them, as in the released version (user_reloaded)
    {
        juce::TemporaryFile temp (".stpreset");
        const auto& preset = saved (released, "user.stpreset");
        temp.getFile().replaceWithData (preset.getData(), preset.getSize());
        StDnProcessor q;
        load (q, session (released, "ui_8"));   // what was there before must not shine through
        st::pumpMessages (0.01);
        for (auto* id : { "delta", "bypass" }) q.param (id).setValueNotifyingHost (0.0f);
        check (q.presets.loadPresetFile (temp.getFile()), "the user preset loads");
        expectValues (q, rel, "user_reloaded", "the user preset has the old values");
        expectUi (q.uiState, Saved (session (released, "ui_8")), "the user preset leaves the window alone");
        check (q.presets.getCurrentName() == "My Tone", "name of the user preset");
        st::pumpMessages (0.01);
    }
}

/** User presets of the old version turn up in the list. Writes to the home folder, so it only runs in a spare one:
    CFFIXED_USER_HOME=<empty folder>. */
void testPresetFolder (const Released& rel)
{
   #if JUCE_MAC
    const auto presetRoot = juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Audio/Presets");
    if (juce::SystemStats::getEnvironmentVariable ("CFFIXED_USER_HOME", {}).isEmpty() || presetRoot.exists())
    {
        std::cout << "  preset folder: skipped (set CFFIXED_USER_HOME to an empty folder)\n";
        return;
    }
    std::cout << "  preset folder\n";
    const auto& preset = saved (released, "user.stpreset");
    const auto folder = presetRoot.getChildFile ("Stokarski Studios/ST DN");   // where 0.1.0 saved it
    folder.createDirectory();
    folder.getChildFile ("My Tone.stpreset").replaceWithData (preset.getData(), preset.getSize());
    {
        StDnProcessor p;
        load (p, session (released, "user_reloaded"));   // refers to that preset
        st::pumpMessages (0.02);
        const int i = p.presets.getCurrentIndex();
        const bool found = juce::isPositiveAndBelow (i, (int) p.presets.getPresets().size()) && p.presets.getPresets()[(size_t) i].name == "My Tone";
        check (found, "a session finds its user preset in the old version's folder");
        load (p, session (released, "learned_stereo"));
        check (found && p.presets.loadPreset (i), "it loads from the list");
        expectValues (p, rel, "user_reloaded", "user preset from the old version's folder");

        // saving one: the same file as the old version wrote
        p.presets.loadPresetFile (folder.getChildFile ("My Tone.stpreset"));
        for (auto* id : { "delta", "bypass" }) p.param (id).setValueNotifyingHost (1.0f);
        check (p.presets.saveUserPreset ("My Tone"), "a user preset can be saved");
        auto now = juce::parseXML (folder.getChildFile ("My Tone.stpreset")), old = juce::parseXML (preset.toString());
        check (now != nullptr && old != nullptr && now->hasTagName (old->getTagName()) && now->getNumAttributes() == old->getNumAttributes()
                   && now->getStringAttribute ("product") == old->getStringAttribute ("product") && now->getStringAttribute ("name") == old->getStringAttribute ("name"), "the preset file's head");
        Tally t ("the preset file's values");
        if (now != nullptr && old != nullptr && now->getFirstChildElement() != nullptr)
            for (auto* e : old->getFirstChildElement()->getChildIterator())
            {
                auto* x = now->getFirstChildElement()->getChildByAttribute ("id", e->getStringAttribute ("id"));
                if (x == nullptr) t.add (false, e->getStringAttribute ("id") + " is gone");
                else t.isNear (x->getDoubleAttribute ("value"), e->getDoubleAttribute ("value"), kPlainTolerance * 300.0, e->getStringAttribute ("id"));
            }
        st::pumpMessages (0.01);
    }
    presetRoot.deleteRecursively();   // the one made above, in the spare home
   #else
    juce::ignoreUnused (rel);
   #endif
}

/** Missing, unknown and broken parts of a state. */
void testOddStates (const Released& rel)
{
    std::cout << "  incomplete and odd states\n";
    const juce::String state ("ui_16");
    const auto& source = session (released, state);
    auto edited = [&source] (const std::function<void (juce::XmlElement&)>& edit)
    {
        auto xml = juce::AudioProcessor::getXmlFromBinary (source.getData(), (int) source.getSize());
        if (xml != nullptr) edit (*xml);
        juce::MemoryBlock mb;
        if (xml != nullptr) juce::AudioProcessor::copyXmlToBinary (*xml, mb);
        return mb;
    };
    auto expectIntact = [&] (const juce::String& what, const std::function<void (juce::XmlElement&)>& edit)
    {
        StDnProcessor p;
        load (p, edited (edit));
        st::pumpMessages (0.01);
        expectValues (p, rel, state, what, kValueTolerance);
        std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());
        draw (*ed);
        ed = nullptr;
        expectValues (p, rel, state, what + ", after the editor was open", kValueTolerance);
        prepare (p);
        juce::AudioBuffer<float> buf (2, 512);
        buf.clear();
        juce::MidiBuffer midi;
        p.processBlock (buf, midi);
        check (buf.getMagnitude (0, 512) <= 0.0f, what + ": silence stays silent");
    };

    expectIntact ("no UI state", [] (juce::XmlElement& x) { x.deleteAllChildElementsWithTagName ("UI"); });
    expectIntact ("empty UI state", [] (juce::XmlElement& x) { x.getChildByName ("UI")->removeAllAttributes(); });
    expectIntact ("no version", [] (juce::XmlElement& x) { x.removeAttribute ("version"); });
    for (auto* profile : { "", "|", "abc", "-60 -61|", "1 2 3 4 5 6|7 8 9 10 11 12|13", "nan nan nan nan nan nan|" })
        expectIntact (juce::String ("learned noise \"") + profile + "\"", [profile] (juce::XmlElement& x) { x.getChildByName ("UI")->setAttribute ("noiseProfile", profile); });
    expectIntact ("unknown UI properties, children and parameters", [] (juce::XmlElement& x)
    {
        auto* ui = x.getChildByName ("UI");
        ui->setAttribute ("fromTheFuture", "yes");
        ui->createNewChildElement ("Panel")->setAttribute ("open", 1);
        auto* p = x.getChildByName ("STATE")->createNewChildElement ("PARAM");
        p->setAttribute ("id", "unknown");
        p->setAttribute ("value", 0.5);
        x.getChildByName ("STATE")->createNewChildElement ("SOMETHING");
        x.createNewChildElement ("ELSE");
    });
    // every choice of the footer's Time menu
    for (auto* seconds : { "2.0", "4.0", "8.0", "16.0" })
    {
        const auto what = juce::String ("display time ") + seconds + " s";
        const auto blob = edited ([&] (juce::XmlElement& x) { x.getChildByName ("UI")->setAttribute ("displaySeconds", seconds); });
        StDnProcessor p;
        load (p, blob);
        openEditor (p, what);
        expectUi (p.uiState, Saved (blob), what);
    }

    // a parameter the state doesn't have is at its default
    {
        const juce::StringArray missing { "strength", "delta" };
        StDnProcessor p;
        load (p, edited ([&] (juce::XmlElement& x)
        {
            auto* s = x.getChildByName ("STATE");
            for (auto& id : missing) s->removeChildElement (s->getChildByAttribute ("id", id), true);
        }));
        expectValues (p, rel, state, "state with missing parameters: the others", kValueTolerance, missing);
        Tally t ("missing parameters are at their default in a new instance");
        for (auto& id : missing) t.isNear (p.param (id).getValue(), p.param (id).getDefaultValue(), kValueTolerance, id);
    }

    // garbage changes nothing
    {
        StDnProcessor p;
        load (p, source);
        juce::MemoryBlock half (source.getData(), source.getSize() / 2), zeros (256, true);
        load (p, half);
        load (p, zeros);
        load (p, {});
        expectValues (p, rel, state, "a broken state leaves the instance as it was", kValueTolerance);
        expectUi (p.uiState, Saved (source), "a broken state leaves the instance as it was");
    }
    st::pumpMessages (0.02);
}

//==============================================================================
struct Played { compat::Rendered sound; int latency = 0; juce::String profile; };

/** Loads a session the way the capture did, plays the reference signal; with the window open, it draws meanwhile. */
Played render (const compat::RenderSpec& spec, const juce::MemoryBlock& state, bool editorOpen)
{
    StDnProcessor p;
    juce::AudioBuffer<float> buf (spec.channels, spec.block);
    juce::MidiBuffer midi;
    auto silence = [&] (int blocks) { for (int i = 0; i < blocks; ++i) { buf.clear(); p.processBlock (buf, midi); } };
    if (spec.cold) load (p, state);
    prepare (p, spec.rate, spec.block, spec.channels);
    if (! spec.cold)
    {
        silence (2);
        load (p, state);
        silence (2);
    }
    if (editorOpen || ! spec.cold) st::pumpMessages (0.01);
    std::unique_ptr<juce::AudioProcessorEditor> ed (editorOpen ? p.createEditor() : nullptr);
    if (! spec.cold)
    {
        silence (2);
        p.releaseResources();
        p.prepareToPlay (spec.rate, spec.block);
    }
    const int every = compat::renderBlocks (spec) / 4;
    Played out;
    out.sound = compat::play (spec, [&] (juce::AudioBuffer<float>& b, int index)
                              {
                                  p.processBlock (b, midi);
                                  if (editorOpen && index % every == 0) { st::pumpMessages (0.005); draw (*ed); }
                              },
                              [&p] (const char* id, float v) { p.param (id).setValueNotifyingHost (v); });
    out.latency = p.getLatencySamples();
    ed = nullptr;
    out.profile = Saved (save (p)).ui["noiseProfile"];
    return out;
}

/** The noise it has learned meanwhile: text with one decimal. */
bool sameProfile (const juce::String& a, const juce::String& b)
{
    if (a == b || sameArithmetic) return a == b;
    const auto x = juce::StringArray::fromTokens (a, " |", {}), y = juce::StringArray::fromTokens (b, " |", {});
    bool same = x.size() == y.size();
    for (int i = 0; same && i < x.size(); ++i) same = x[i].isEmpty() == y[i].isEmpty() && std::abs (x[i].getFloatValue() - y[i].getFloatValue()) < 0.11f;
    return same;
}

/** The same samples come out as from the released binary: every block on the same CPU type, else the kept pieces closely. */
void testSound (const Released& rel)
{
    std::cout << "  sound (" << (sameArithmetic ? "every sample identical" : "other arithmetic than the references: with a tolerance") << ")\n";
    const auto samples = table ("renders.f32");
    size_t offset = 0;
    int identical = 0, pieces = 0;
    double worst = -999.0;
    for (auto& spec : compat::renderSpecs())
    {
        const auto it = rel.renders.find (spec.name);
        if (it == rel.renders.end()) continue;   // reported above
        const auto& ref = it->second;
        const int perPiece = spec.channels * compat::kKeptSamples;
        const auto length = (size_t) (perPiece * compat::kKeptPieces);
        const auto* old = static_cast<const float*> (samples.getData()) + offset;
        offset += length;
        const bool enough = offset * sizeof (float) <= samples.getSize();
        check (enough, juce::String (spec.name) + ": samples of the reference");
        if (! enough) continue;

        for (bool editorOpen : { false, true })   // an open window must not change the sound either
        {
            const auto what = juce::String (spec.name) + (editorOpen ? " (editor open)" : "");
            const auto now = render (spec, session (released, spec.state), editorOpen);
            check (now.sound.input == ref.input, what + ": the test signal is the one the reference was made with");
            check (now.latency == ref.latency, what + " latency " + juce::String (now.latency) + ", was " + juce::String (ref.latency));
            check (sameProfile (now.profile, ref.profile), what + " learns the same noise: " + now.profile + ", was " + ref.profile);
            const bool sameLength = now.sound.kept.size() == length && now.sound.hashes.size() == ref.hashes.size() && (int) ref.hashes.size() == compat::numHashes (spec);
            check (sameLength, what + ": length of the reference");
            if (! sameLength) continue;

            double db = -999.0, level = 0.0;
            for (int k = 0; k < compat::kKeptPieces; ++k)
            {
                double sum = 0.0, diff = 0.0;
                for (int i = k * perPiece; i < (k + 1) * perPiece; ++i)
                {
                    sum += (double) old[i] * old[i];
                    diff += ((double) now.sound.kept[(size_t) i] - old[i]) * ((double) now.sound.kept[(size_t) i] - old[i]);
                }
                level += sum;
                if (diff > 0.0) db = juce::jmax (db, 10.0 * std::log10 (diff / juce::jmax (sum, perPiece * kQuietest * kQuietest)));
            }
            check (level > 0.0, what + ": the reference isn't silent");
            worst = juce::jmax (worst, db);
            int same = 0, first = -1;
            for (size_t b = 0; b < ref.hashes.size(); ++b)
            {
                if (now.sound.hashes[b] == ref.hashes[b]) ++same;
                else if (first < 0) first = (int) b;
            }
            identical += same;
            pieces += (int) ref.hashes.size();
            const auto result = juce::String (same) + " of " + juce::String (ref.hashes.size()) + " stretches identical"
                                + (first >= 0 ? ", first difference after " + juce::String (first * compat::blocksPerHash (spec) * spec.block / spec.rate, 2) + " s, kept samples at most " + juce::String (db, 1) + " dB off" : juce::String());
            if (sameArithmetic) check (first < 0 && db < -998.0, what + " sounds as before: " + result);
            else
            {
                if (! editorOpen) std::cout << "    " << what << ": " << result << "\n";
                check (db < kSoundToleranceDb, what + " sounds as before: " + result);
            }
        }
    }
    comparisons += pieces;
    check (offset * sizeof (float) == samples.getSize(), "no reference samples left over");
    std::cout << "    " << identical << " of " << pieces << " stretches identical" << (worst > -998.0 ? ", kept samples at most " + juce::String (worst, 1) + " dB off" : juce::String()) << "\n";
}

//==============================================================================
#if JUCE_MAC
/** A released AU, loaded from its bundle (registered in this process only). */
struct OldAu
{
    AudioUnit unit = nullptr;
    juce::AudioBuffer<float> in { 2, 512 }, out { 2, 512 };
    Float64 time = 0;

    explicit OldAu (const juce::File& component)
    {
        auto* lib = dlopen (component.getChildFile ("Contents/MacOS/ST DN").getFullPathName().toRawUTF8(), RTLD_NOW | RTLD_LOCAL);
        if (lib == nullptr) return;
        const auto factory = (AudioComponentFactoryFunction) dlsym (lib, "ST_DNAUFactory");
        if (factory == nullptr) return;
        const AudioComponentDescription d { kAudioUnitType_Effect, 'Stdn', 'StAu', 0, 0 };
        static UInt32 version = 1;   // one registration (in this process only) per name and version
        CFStringRef name = ("Released: ST DN " + juce::String (version)).toCFString();
        const auto c = AudioComponentRegister (&d, name, version++, factory);
        CFRelease (name);
        if (c == nullptr || AudioComponentInstanceNew (c, &unit) != noErr) return;
        const Float64 rate = 48000.0;
        for (auto scope : { kAudioUnitScope_Input, kAudioUnitScope_Output }) AudioUnitSetProperty (unit, kAudioUnitProperty_SampleRate, scope, 0, &rate, sizeof (rate));
        const UInt32 frames = 512;
        AudioUnitSetProperty (unit, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, 0, &frames, sizeof (frames));
        const AURenderCallbackStruct cb { pull, this };
        AudioUnitSetProperty (unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0, &cb, sizeof (cb));
        AudioUnitInitialize (unit);
    }
    ~OldAu() { if (unit != nullptr) { AudioUnitUninitialize (unit); AudioComponentInstanceDispose (unit); } }

    static OSStatus pull (void* self, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 n, AudioBufferList* l)
    {
        auto& a = *static_cast<OldAu*> (self);
        for (UInt32 c = 0; c < l->mNumberBuffers; ++c)
        {
            if (l->mBuffers[c].mData == nullptr) l->mBuffers[c].mData = a.in.getWritePointer ((int) c);
            else memcpy (l->mBuffers[c].mData, a.in.getReadPointer ((int) c), n * sizeof (float));
        }
        return noErr;
    }
    void process()
    {
        struct { AudioBufferList l; ::AudioBuffer second; } list;
        list.l.mNumberBuffers = 2;
        for (int c = 0; c < 2; ++c) list.l.mBuffers[c] = { 1, 512 * sizeof (float), out.getWritePointer (c) };
        AudioTimeStamp ts {};
        ts.mSampleTime = time;
        ts.mFlags = kAudioTimeStampSampleTimeValid;
        time += 512;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender (unit, &flags, &ts, 0, 512, &list.l) != noErr) { out.clear(); return; }
        for (int c = 0; c < 2; ++c)
            if (list.l.mBuffers[c].mData != out.getWritePointer (c)) out.copyFrom (c, 0, static_cast<const float*> (list.l.mBuffers[c].mData), 512);
    }
    void silence (int blocks) { in.clear(); for (int i = 0; i < blocks; ++i) process(); }
    compat::Rendered render (const compat::RenderSpec& spec)
    {
        AudioUnitUninitialize (unit);
        AudioUnitInitialize (unit);
        return compat::play (spec, [this] (juce::AudioBuffer<float>& b, int)
        {
            for (int c = 0; c < 2; ++c) in.copyFrom (c, 0, b, c, 0, 512);
            process();
            for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, out, c, 0, 512);
        }, [] (const char*, float) {});
    }

    /** The state it would give Logic to save. */
    juce::MemoryBlock save() const
    {
        juce::MemoryBlock mb;
        CFPropertyListRef info = nullptr;
        UInt32 size = sizeof (info);
        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &info, &size) != noErr) return mb;
        if (const auto own = (CFDataRef) CFDictionaryGetValue ((CFDictionaryRef) info, CFSTR ("jucePluginState")))
            mb.append (CFDataGetBytePtr (own), (size_t) CFDataGetLength (own));
        CFRelease (info);
        return mb;
    }
    bool load (const juce::MemoryBlock& mb) const
    {
        CFPropertyListRef info = nullptr;
        UInt32 size = sizeof (info);
        if (AudioUnitGetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &info, &size) != noErr) return false;
        CFMutableDictionaryRef d = CFDictionaryCreateMutableCopy (nullptr, 0, (CFDictionaryRef) info);
        CFDataRef data = CFDataCreate (nullptr, static_cast<const UInt8*> (mb.getData()), (CFIndex) mb.getSize());
        CFDictionarySetValue (d, CFSTR ("jucePluginState"), data);
        CFPropertyListRef edited = d;
        const auto result = AudioUnitSetProperty (unit, kAudioUnitProperty_ClassInfo, kAudioUnitScope_Global, 0, &edited, sizeof (edited));
        CFRelease (data);
        CFRelease (d);
        CFRelease (info);
        return result == noErr;
    }
    double get (const Released::Param& r) const   // normalised; a choice comes back as a step number
    {
        AudioUnitParameterValue v = -1.0f;
        AudioUnitGetParameter (unit, r.hostId, kAudioUnitScope_Global, 0, &v);
        return r.steps > 1 ? v / (float) (r.steps - 1) : v;
    }
    int latency() const
    {
        Float64 seconds = -1.0;
        UInt32 size = sizeof (seconds);
        AudioUnitGetProperty (unit, kAudioUnitProperty_Latency, kAudioUnitScope_Global, 0, &seconds, &size);
        return juce::roundToInt (seconds * 48000.0);
    }
};

/** The released AU, recognised by its binary: $STDN_RELEASED_AU, any folder in dist/ of the checkout or above it, or the
    installed one while that still is the release. */
juce::File findReleasedAu (const Released& rel)
{
    std::vector<juce::File> places;
    if (const auto v = juce::SystemStats::getEnvironmentVariable ("STDN_RELEASED_AU", {}); v.isNotEmpty()) places.emplace_back (v);
    for (auto dir = juce::File (__FILE__).getParentDirectory(); dir != dir.getParentDirectory(); dir = dir.getParentDirectory())
        for (auto& f : dir.getChildFile ("dist").findChildFiles (juce::File::findDirectories, false)) places.push_back (f.getChildFile ("ST DN.component"));
    if (const auto user = juce::SystemStats::getLogonName(); user.isNotEmpty())   // (not the home folder: the tests run with a spare one)
        places.emplace_back ("/Users/" + user + "/Library/Audio/Plug-Ins/Components/ST DN.component");
    for (auto& f : places)
    {
        const auto binary = f.getChildFile ("Contents/MacOS/ST DN");
        juce::MemoryBlock mb;
        if (binary.getSize() == rel.auSize && binary.loadFileAsData (mb) && compat::hashOf (mb.getData(), mb.getSize()) == rel.auHash) return f;
    }
    return {};
}

/** Side by side with the released version: the same files saved, sessions of this build open there as they were (going back),
    and random settings sound the same in both. Needs the released AU. */
void testOldBinary (const Released& rel)
{
    const auto au = findReleasedAu (rel);
    if (au == juce::File()) { std::cout << "  side by side with " << released << ": skipped (the released AU isn't here, see fixtures/README.md)\n"; return; }
    std::cout << "  side by side with " << released << " (" << au.getFullPathName() << ")\n";
    OldAu old (au);
    check (old.unit != nullptr, "the released AU loads");
    if (old.unit == nullptr) return;
    check (Saved (old.save()).version == released, "the released AU is that version");

    // the same sessions one after another into one old and one new instance: the same file comes out, to the last digit
    {
        StDnProcessor p;
        Tally t ("the released version and this build save the same numbers");
        auto both = [&] (const juce::String& step, const juce::MemoryBlock& toOld, const juce::MemoryBlock& toNew)
        {
            check (old.load (toOld), "the released version loads " + step);
            load (p, toNew);
            st::pumpMessages (0.005);
            const auto a = old.save(), b = save (p);
            const Saved was (a), now (b);
            for (auto& [id, value] : was.plain)
            {
                auto* q = p.apvts.getParameter (id);
                const auto it = now.plain.find (id);
                if (q == nullptr || it == now.plain.end()) t.add (false, step + " " + id + " is gone");
                else t.isNear (it->second, value, sameArithmetic ? 0.0 : plainTolerance (value, *q), step + " " + id);
            }
            t.add (was.ui == now.ui, step + ": editor state");
            return std::pair { a, b };
        };
        for (auto& s : rel.states)
        {
            const auto& blob = session (released, s);
            const auto [a, b] = both (s, blob, blob);
            both ("default after " + s, session (released, "default"), session (released, "default"));
            both (s + " saved again", a, b);
        }
    }

    for (auto& s : rel.states)
    {
        const auto what = "the released version with the new " + s + " session";
        StDnProcessor p;
        load (p, session (released, s));
        st::pumpMessages (0.005);
        openEditor (p, what);   // adds this build's own editor state
        const auto blob = save (p);
        const Saved now (blob);
        OldAu fresh (au);       // (one that has learned noise keeps it when the next session has none)
        check (fresh.unit != nullptr && fresh.load (blob), what + " takes it");
        st::pumpMessages (0.01);
        {
            Tally t (what + " has the same values");
            for (auto& r : rel.params)
                if (auto* q = p.apvts.getParameter (r.id)) t.isNear (fresh.get (r), q->getValue(), kReloadTolerance, r.id);
        }
        const Saved back (fresh.save());
        check (back.presetName == now.presetName && back.ui == now.ui, what + " has the same preset name, learned noise and window");
        check (fresh.latency() == rel.latency.at (s), what + " latency " + juce::String (fresh.latency()) + ", was " + juce::String (rel.latency.at (s)));
    }

    // random settings and learned noise, the same session in both
    const compat::RenderSpec spec { "random", "", 48000.0, 512, 2, false, false, false };
    juce::Random random (4711);
    Tally sound ("the released version and this build sound the same with random settings"), profiles ("... and learn the same noise");
    int silent = 0;
    for (int i = 0; i < 40; ++i)
    {
        StDnProcessor p;
        for (auto* q : p.getParameters()) q->setValueNotifyingHost (random.nextFloat());
        if (i % 4 != 0) p.param ("threshold").setValueNotifyingHost (0.25f + 0.4f * random.nextFloat());   // around the noise and the notes
        p.param ("delta").setValueNotifyingHost (i % 5 == 4 ? 1.0f : 0.0f);
        p.param ("bypass").setValueNotifyingHost (0.0f);
        juce::StringArray rows;
        for (int c = 0; c < 2; ++c)
        {
            juce::StringArray row;
            for (int k = 0; k < 6; ++k) row.add (juce::String (-50.0f - 25.0f * random.nextFloat() - 3.0f * (float) k, 1));
            rows.add (i % 6 == 5 && c == 1 ? juce::String() : row.joinIntoString (" "));
        }
        auto xml = std::move (Saved (save (p)).xml);
        auto* ui = xml != nullptr ? xml->getChildByName ("UI") : nullptr;
        check (ui != nullptr, "this build saves its editor state");
        if (ui == nullptr) return;
        ui->setAttribute ("noiseProfile", rows.joinIntoString ("|"));
        juce::MemoryBlock blob;
        juce::AudioProcessor::copyXmlToBinary (*xml, blob);

        old.silence (8);   // what it heard before has faded
        old.load (blob);
        st::pumpMessages (0.01);
        old.silence (4);
        const auto now = render (spec, blob, false);
        const auto was = old.render (spec);
        const auto name = "setting " + juce::String (i);
        profiles.add (sameProfile (now.profile, Saved (old.save()).ui["noiseProfile"]), name);
        if (was.peak < 1.0e-4f) ++silent;
        if (sameArithmetic)
            for (size_t b = 0; b < now.sound.hashes.size(); ++b) sound.add (now.sound.hashes[b] == was.hashes[b], name + " stretch " + juce::String ((int) b));
        else
            for (size_t k = 0; k < now.sound.kept.size(); ++k) sound.isNear (now.sound.kept[k], was.kept[k], 1.0e-3 * juce::jmax (1.0f, was.peak), name);
    }
    check (silent == 0, "the random settings can be heard");
}
#endif
} // namespace

/** Returns the number of failures; adds the number of checks to `numChecks`. Needs a ScopedJuceInitialiser_GUI. */
int runStateCompat (int& numChecks)
{
    std::cout << std::unitbuf << "State compatibility with the released version\n";   // shown up to the end even if something crashes
    checks = failures = comparisons = 0;
    const Released rel;
    testParameters (rel);
    {
        StDnProcessor p;
        if (std::any_of (rel.params.begin(), rel.params.end(), [&p] (auto& r) { return p.apvts.getParameter (r.id) == nullptr; }))
        {
            std::cout << "  stopped: a released parameter is gone. " << failures << " failures\n";
            numChecks += checks;
            return failures;
        }
    }
    testRanges (rel);
    testStates (rel);
    testPresets (rel);
    testPresetFolder (rel);
    testOddStates (rel);
    testSound (rel);
   #if JUCE_MAC
    testOldBinary (rel);
   #endif
    std::cout << "  " << checks << " checks (" << comparisons << " single comparisons), " << failures << " failures\n";
    numChecks += checks;
    return failures;
}
