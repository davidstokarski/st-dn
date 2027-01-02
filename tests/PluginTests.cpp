// ST DN whole-plugin tests: transparency, zero latency, noise reduction (hum, buzz, hiss, EMI; also behind a high-gain
// amp), what happens to the guitar, smoothness, the learned profile, stress, state, CPU, sessions of the released version
// (StateCompat.cpp; alone with --state-compat). --snapshot <dir> renders the editor; --render <in.wav> <out.wav>
// [id=value ...] processes a file; --demo <dir> writes before / after WAVs.
#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "Signals.h"
#include "PlainLevelRaster.h"
#include <thread>
#include <st_shell/testing/st_gestures.h>
#include <st_shell/testing/st_pictures.h>
#include <st_shell/testing/st_cards.h>
#include <st_shell/testing/st_load.h>
#if ! JUCE_WINDOWS
 #include <cstdlib>
#endif

using namespace stdn;
using signals::Buffer;

namespace
{
int failures = 0;
void check (bool ok, const juce::String& what)
{
    if (! ok) { ++failures; std::cout << "FAIL: " << what << "\n"; }
}

void setParam (StDnProcessor& p, const juce::String& id, float plain)
{
    auto& prm = p.param (id);
    prm.setValueNotifyingHost (prm.convertTo0to1 (plain));
}
float getParam (StDnProcessor& p, const juce::String& id) { return p.param (id).convertFrom0to1 (p.param (id).getValue()); }

using Values = std::vector<std::pair<juce::String, float>>;
std::unique_ptr<StDnProcessor> make (const Values& values = {}, double sr = 48000.0, int block = 512, int channels = 1)
{
    auto p = std::make_unique<StDnProcessor>();
    for (auto& [id, v] : values) setParam (*p, id, v);
    p->setPlayConfigDetails (channels, channels, sr, block);
    p->prepareToPlay (sr, block);
    return p;
}

Buffer run (StDnProcessor& p, const Buffer& in, int block = 512)
{
    Buffer out (in);
    juce::MidiBuffer midi;
    for (int pos = 0; pos < in.getNumSamples(); pos += block)
    {
        const int n = juce::jmin (block, in.getNumSamples() - pos);
        float* ptrs[2] = { out.getWritePointer (0, pos), out.getNumChannels() > 1 ? out.getWritePointer (1, pos) : nullptr };
        Buffer b (ptrs, out.getNumChannels(), n);
        p.processBlock (b, midi);
    }
    return out;
}

float rmsDb (const Buffer& b, double from, double to, double sr = 48000.0)
{
    return juce::Decibels::gainToDecibels (b.getRMSLevel (0, (int) (from * sr), (int) ((to - from) * sr)), -200.0f);
}
Buffer minus (const Buffer& a, const Buffer& b)
{
    Buffer o (a);
    for (int c = 0; c < o.getNumChannels(); ++c) o.addFrom (c, 0, b, c, 0, o.getNumSamples(), -1.0f);
    return o;
}
/** Above 3 kHz: the fizz of the noise, where a ringing note no longer hides it. */
Buffer highs (const Buffer& in)
{
    Buffer o (in);
    st::dsp::Biquad hp;
    hp.prepare (o.getNumChannels());
    hp.setParameters (st::dsp::BiquadType::highPass, 48000.0, 3000.0, 0.7);
    hp.process (o, o.getNumSamples());
    return o;
}
bool identical (const Buffer& a, const Buffer& b, int from = 0)
{
    for (int c = 0; c < a.getNumChannels(); ++c)
        for (int i = from; i < a.getNumSamples(); ++i)
            if (! juce::exactlyEqual (a.getSample (c, i), b.getSample (c, i))) return false;
    return true;
}
bool allFinite (const Buffer& b) { return st::dsp::isFiniteBuffer (b, b.getNumSamples()); }
juce::String f1 (float v) { return juce::String (v, 1); }
} // namespace

//==============================================================================
static void testTransparency()
{
    std::cout << "Transparency and latency\n";
    const auto di = signals::mix (signals::guitar (48000.0, 2), signals::noise (signals::Noise::emi, 48000.0, 8.0, -60.0f, 2));
    {
        auto p = make ({ { ids::strength, 0.0f } }, 48000.0, 512, 2);
        check (identical (run (*p, di), di), "strength 0 % passes every sample unchanged");
    }
    {
        auto p = make ({ { ids::bypass, 1.0f } }, 48000.0, 512, 2);
        check (identical (run (*p, di), di), "bypass passes every sample unchanged");
    }
    {
        // a signal above the threshold in every band: bit-exact once open
        const auto loud = signals::noise (signals::Noise::hiss, 48000.0, 1.0, -12.0f);
        auto p = make();
        check (identical (run (*p, loud), loud, 480), "a signal above the threshold passes bit for bit (after 10 ms)");
    }
    {
        // zero latency: the first sample of a click is already in the output
        auto p = make();
        check (p->getLatencySamples() == 0, "reports no latency");
        Buffer click (1, 9600);
        click.clear();
        for (int i = 0; i < 2400; ++i) click.setSample (0, 4800 + i, (i % 2 ? 0.6f : -0.6f) * std::exp (-(float) i / 600.0f));
        const auto out = run (*p, click);
        int at = -1;
        for (int i = 0; i < 9600 && at < 0; ++i) if (std::abs (out.getSample (0, i)) > 0.3f) at = i;
        check (at >= 4800 && at - 4800 <= 24, "opens within 0.5 ms (" + juce::String (at - 4800) + " samples)");
    }
    {
        auto a = make(), b = make ({ { ids::delta, 1.0f } });
        const auto mono = signals::mix (signals::guitar (48000.0), signals::noise (signals::Noise::emi, 48000.0, 8.0, -60.0f));
        const auto wet = run (*a, mono), removed = run (*b, mono);
        const auto rest = minus (minus (mono, wet), removed);
        check (rest.getMagnitude (0, rest.getNumSamples()) < 1.0e-6f, "Delta + output = input");
    }
}

static void testNoise()
{
    std::cout << "Noise reduction while nothing is played (threshold 10 dB above the noise)\n";
    const std::pair<signals::Noise, const char*> kinds[] = { { signals::Noise::hum, "hum" }, { signals::Noise::buzz, "buzz" },
                                                              { signals::Noise::hiss, "hiss" }, { signals::Noise::emi, "EMI" } };
    for (float level : { -70.0f, -58.0f, -45.0f })
        for (auto [kind, name] : kinds)
            for (double mains : { 50.0, 60.0 })
            {
                const auto in = signals::noise (kind, 48000.0, 3.0, level, 1, mains);
                auto p = make ({ { ids::threshold, level + 10.0f } });
                const auto out = run (*p, in);
                const float di = rmsDb (out, 1.0, 3.0) - rmsDb (in, 1.0, 3.0);
                const float amped = rmsDb (signals::amp (out, 48000.0), 1.0, 3.0) - rmsDb (signals::amp (in, 48000.0), 1.0, 3.0);
                if (mains > 55.0) std::cout << "  " << juce::String (name).paddedRight (' ', 5) << " " << level << " dB: DI " << f1 (di) << " dB, behind a high-gain amp " << f1 (amped) << " dB\n";
                check (di < -26.0f, juce::String (name) + " at " + f1 (level) + ": " + f1 (di));
                check (amped < -20.0f, juce::String (name) + " amped at " + f1 (level) + ": " + f1 (amped));
                // never opens on the noise itself: steady output, no sputter
                float hi = -200.0f;
                for (double t = 1.0; t < 2.9; t += 0.1) hi = juce::jmax (hi, rmsDb (out, t, t + 0.1));
                const float burst = hi - rmsDb (out, 1.0, 3.0);
                check (burst < 2.0f, juce::String (name) + " residue is steady: " + f1 (burst) + " dB");
            }
    // Strength is monotonic
    float last = 1.0f;
    const auto in = signals::noise (signals::Noise::emi, 48000.0, 2.0, -58.0f);
    for (float s : { 0.0f, 25.0f, 50.0f, 75.0f, 100.0f })
    {
        auto p = make ({ { ids::threshold, -46.0f }, { ids::strength, s } });
        const float r = rmsDb (run (*p, in), 1.0, 2.0) - rmsDb (in, 1.0, 2.0);
        std::cout << "  Strength " << s << " %: " << f1 (r) << " dB\n";
        check (r < last, "more strength removes more");
        last = r;
    }
}

static void testGuitar()
{
    std::cout << "The guitar: what it loses, and the noise under it\n";
    const auto clean = signals::guitar (48000.0);
    for (float level : { -66.0f, -54.0f })
    {
        // The same DI with the noise the right way up and inverted: the detectors do the same, so half the sum is what
        // happened to the guitar and half the difference is what happened to the noise.
        const auto noise = signals::noise (signals::Noise::emi, 48000.0, 8.0, level);
        auto p = make ({ { ids::threshold, level + 6.0f } }), q = make ({ { ids::threshold, level + 6.0f } });
        const auto a = run (*p, signals::mix (clean, noise)), b = run (*q, minus (clean, noise));
        auto guitar = signals::mix (a, b), residue = minus (a, b);
        guitar.applyGain (0.5f);
        residue.applyGain (0.5f);
        const auto lost = minus (guitar, clean);

        struct Part { const char* name; double from, to; };
        for (auto part : { Part { "chug pick", 1.0, 1.01 }, { "chug", 1.0, 1.14 }, { "chord pick", 2.6, 2.61 }, { "chord ring", 2.7, 4.4 }, { "lead pick", 5.4, 5.41 },
                           { "lead ring", 5.5, 7.0 } })
        {
            const float loss = rmsDb (lost, part.from, part.to) - rmsDb (clean, part.from, part.to);
            const float under = rmsDb (highs (residue), part.from, part.to) - rmsDb (highs (noise), part.from, part.to);
            std::cout << "  noise " << level << ", " << juce::String (part.name).paddedRight (' ', 10) << ": guitar changed " << f1 (loss) << " dB, noise above 3 kHz under it " << f1 (under) << " dB\n";
            check (loss < (part.to - part.from < 0.02 ? -40.0f : -20.0f), juce::String (part.name) + " changed " + f1 (loss));
        }
        for (auto [from, to] : { std::pair { 0.3, 0.95 }, { 4.75, 5.35 } })
        {
            const float r = rmsDb (residue, from, to) - rmsDb (noise, from, to);
            check (r < -24.0f, "pause at " + f1 ((float) from) + " s: " + f1 (r));
        }
        // between chugs (from 45 ms after the hand stops the string)
        const float gap = rmsDb (residue, 1.21, 1.245) - rmsDb (noise, 1.21, 1.245);
        std::cout << "  noise " << level << ", between chugs: " << f1 (gap) << " dB\n";
        check (gap < -12.0f, "between chugs " + f1 (gap));
    }
}

static void testSmoothness()
{
    std::cout << "Smoothness: a note ringing out fades without chatter, low notes are not modulated\n";
    for (double hz : { 46.2, 82.4, 196.0 })
    {
        // a note decaying 12 dB/s through the threshold
        const int n = 48000 * 5;
        Buffer in (1, n);
        for (int i = 0; i < n; ++i)
        {
            const double t = i / 48000.0, w = juce::MathConstants<double>::twoPi * hz * t;
            in.setSample (0, i, (float) (0.05 * std::pow (10.0, -12.0 * t / 20.0) * (std::sin (w) + 0.5 * std::sin (2 * w) + 0.25 * std::sin (3 * w + 1.0))));
        }
        auto p = make ({ { ids::threshold, -55.0f }, { ids::release, 6.0f } });
        const auto out = run (*p, in);
        // the gain (measured per cycle pair) only ever falls
        const int w = (int) (2.0 * 48000.0 / hz);
        float g0 = 0.0f, rise = 0.0f, depth = 0.0f;
        for (int s = 4800; s + w < n; s += w)
        {
            const float g = juce::Decibels::gainToDecibels (out.getRMSLevel (0, s, w) / in.getRMSLevel (0, s, w), -200.0f);
            rise = juce::jmax (rise, g - g0);
            depth = juce::jmin (depth, g);
            g0 = g;
        }
        std::cout << "  " << hz << " Hz: gain falls to " << f1 (depth) << " dB, largest rise " << juce::String (rise, 2) << " dB\n";
        check (rise < 0.5f && depth < -15.0f, "chatter at " + juce::String (hz) + " Hz: " + juce::String (rise, 2));
    }
}

static void testProfile()
{
    std::cout << "Learned noise profile\n";
    auto p = make ({ { ids::threshold, -45.0f } });
    check (p->getDenoiser().getProfile().isEmpty() && p->getDenoiser().getNoiseFloorDb() < -119.0f, "nothing learned at first");
    run (*p, signals::noise (signals::Noise::hum, 48000.0, 2.0, -60.0f));
    const auto profile = p->getDenoiser().getProfile();
    const auto v = juce::StringArray::fromTokens (profile, " ", {});
    std::cout << "  hum at -60 dB: " << profile << "\n";
    check (std::abs (p->getDenoiser().getNoiseFloorDb() + 60.0f) < 1.5f, "floor found: " + f1 (p->getDenoiser().getNoiseFloorDb()));
    check (v[5].getFloatValue() < v[0].getFloatValue() - 30.0f, "hum has no highs");

    run (*p, signals::noise (signals::Noise::hiss, 48000.0, 10.0, -60.0f));   // the noise changes character
    check (juce::StringArray::fromTokens (p->getDenoiser().getProfile(), " ", {})[5].getFloatValue() > -66.0f, "follows a new noise");

    const auto before = p->getDenoiser().getProfile();
    Buffer silent (1, 96000);
    silent.clear();
    run (*p, silent);
    check (std::abs (juce::StringArray::fromTokens (p->getDenoiser().getProfile(), " ", {})[0].getFloatValue() - before.getFloatValue()) < 0.3f, "empty regions teach nothing");
    const auto saved = p->getDenoiser().getProfile();

    // saved with the session, usable before any audio ran
    juce::MemoryBlock mb, again;
    setParam (*p, ids::strength, 33.0f);
    p->getStateInformation (mb);
    auto q = std::make_unique<StDnProcessor>();
    q->setStateInformation (mb.getData(), (int) mb.getSize());
    check (q->getDenoiser().getProfile() == saved, "profile restored with the session");
    check (std::abs (getParam (*q, ids::strength) - 33.0f) < 0.1f, "parameters restored");
    q->getStateInformation (again);
    auto r = std::make_unique<StDnProcessor>();
    r->setStateInformation (again.getData(), (int) again.getSize());
    r->setPlayConfigDetails (1, 1, 48000.0, 512);
    r->prepareToPlay (48000.0, 512);
    run (*r, silent);
    check (r->getDenoiser().getProfile() == saved, "survives a save without playback");

    // hosts do both on threads of their own, too, and may bounce before the message thread has heard of it
    juce::MemoryBlock away;
    auto s = std::make_unique<StDnProcessor>();
    juce::String atOnce;
    std::thread ([&]
    {
        p->getStateInformation (away);
        s->setStateInformation (away.getData(), (int) away.getSize());
        atOnce = s->getDenoiser().getProfile();
    }).join();
    check (atOnce == saved, "saved and restored on a thread of the host's: there at once");
    check (! s->uiState.hasProperty ("noiseProfile"), "which leaves the window's state to the message thread");
}

static void testStress()
{
    std::cout << "Stress: block sizes, sample rates, stereo, bad input, presets\n";
    const auto di = signals::mix (signals::guitar (48000.0, 2), signals::noise (signals::Noise::emi, 48000.0, 8.0, -55.0f, 2));
    auto ref = make ({}, 48000.0, 512, 2);
    const auto expected = run (*ref, di);
    for (int block : { 1, 7, 63, 64, 65, 333, 2048 })
    {
        auto p = make ({}, 48000.0, block, 2);
        const auto out = run (*p, di, block);
        check (minus (out, expected).getMagnitude (0, di.getNumSamples()) < 1.0e-6f, "block size " + juce::String (block) + " renders the same");
    }
    for (double sr : { 22050.0, 44100.0, 88200.0, 96000.0, 192000.0 })
    {
        const auto noise = signals::noise (signals::Noise::emi, sr, 2.0, -58.0f);
        auto p = make ({ { ids::threshold, -48.0f } }, sr);
        const auto out = run (*p, noise);
        const float r = rmsDb (out, 1.0, 2.0, sr) - rmsDb (noise, 1.0, 2.0, sr);
        check (allFinite (out) && r < -26.0f, juce::String (sr) + " Hz: " + f1 (r));
    }
    {
        // channels are independent: two DIs on one stereo track don't open each other
        Buffer two (2, 96000);
        const auto noise = signals::noise (signals::Noise::emi, 48000.0, 2.0, -60.0f);
        for (int i = 0; i < 96000; ++i) { two.setSample (0, i, 0.3f * std::sin (0.05f * (float) i)); two.setSample (1, i, noise.getSample (0, i)); }
        auto p = make ({}, 48000.0, 512, 2);
        const auto out = run (*p, two);
        check (juce::Decibels::gainToDecibels (out.getRMSLevel (1, 48000, 48000) / two.getRMSLevel (1, 48000, 48000)) < -26.0f, "channels are independent");
    }
    {
        auto p = make();
        Buffer bad (1, 48000);
        bad.clear();
        bad.setSample (0, 100, std::numeric_limits<float>::quiet_NaN());
        bad.setSample (0, 200, std::numeric_limits<float>::infinity());
        bad.setSample (0, 300, 50.0f);
        check (allFinite (run (*p, bad)), "NaN / Inf in, finite out");
        const auto noise = signals::noise (signals::Noise::emi, 48000.0, 2.0, -62.0f);
        check (rmsDb (run (*p, noise), 1.0, 2.0) - rmsDb (noise, 1.0, 2.0) < -26.0f, "works on after bad input");
    }
    {
        // moving every control while playing: no clicks beyond the signal, no NaN
        auto p = make ({}, 48000.0, 64, 2);
        juce::Random rng (2);
        Buffer out (di);
        juce::MidiBuffer midi;
        for (int pos = 0; pos + 64 <= di.getNumSamples(); pos += 64)
        {
            setParam (*p, ids::threshold, -90.0f + 90.0f * rng.nextFloat());
            setParam (*p, ids::strength, 100.0f * rng.nextFloat());
            setParam (*p, ids::release, 1.0f + 299.0f * rng.nextFloat());
            setParam (*p, ids::bypass, rng.nextFloat() > 0.9f ? 1.0f : 0.0f);
            float* ptrs[2] = { out.getWritePointer (0, pos), out.getWritePointer (1, pos) };
            Buffer b (ptrs, 2, 64);
            p->processBlock (b, midi);
        }
        check (allFinite (out) && out.getMagnitude (0, out.getNumSamples()) <= di.getMagnitude (0, di.getNumSamples()) * 1.5f, "automation stays bounded");
    }
    {
        auto p = make();
        setParam (*p, ids::bypass, 1.0f);
        for (int i = 0; i < (int) p->presets.getPresets().size(); ++i)
        {
            p->presets.loadPreset (i);
            check (getParam (*p, ids::bypass) > 0.5f, "presets leave Bypass alone");
        }
    }
    {
        auto p = make();
        auto& text = p->param (ids::threshold);
        check (std::abs (text.convertFrom0to1 (text.getValueForText ("46")) + 46.0f) < 0.06f, "typing 46 means -46 dB");
    }
    {
        auto p = make();
        // also in the texts that only this plug-in reads
        auto typed = [&] (const juce::String& id, const char* text) { auto& prm = p->param (id); return prm.convertFrom0to1 (prm.getValueForText (text)); };
        check (std::abs (typed (ids::strength, "12,5 %") - 12.5f) < 0.06f
               && std::abs (typed (ids::strength, "50%") - 50.0f) < 0.06f
               && std::abs (typed (ids::threshold, "46,5") + 46.5f) < 0.06f, "typed values take a decimal comma");
    }
    {
        auto p = make ({}, 48000.0, 128, 2);
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        run (*p, di, 128);
        std::cout << "  CPU (stereo, 48 kHz): " << juce::String (100.0 * (juce::Time::getMillisecondCounterHiRes() - t0) / 8000.0, 2) << " % of real time\n";
    }
}

//==============================================================================
/** An editor without a screen: audio and frames advance together, 60 frames a second. */
struct Window
{
    std::unique_ptr<StDnProcessor> p;
    std::unique_ptr<juce::AudioProcessorEditor> owned;
    StDnEditor& ed;
    juce::Image image;
    const Buffer sound;
    int pos = 0;
    bool silent = false;

    Window (const Values& values, Buffer s)
        : p (make (values, 48000.0, 400, 2)), owned (p->createEditor()), ed (dynamic_cast<StDnEditor&> (*owned)), sound (std::move (s))
    {
        ed.setSize (StDnEditor::designWidth, StDnEditor::designHeight);
        ed.driveFramesManually();
        image = juce::Image (juce::Image::ARGB, 2 * ed.getWidth(), 2 * ed.getHeight(), true);
    }
    ~Window() { owned.reset(); }

    void audio()
    {
        juce::MidiBuffer midi;
        for (int half = 0; half < 2; ++half)
        {
            Buffer b (2, 400);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < 400; ++i) b.setSample (c, i, silent ? 0.0f : sound.getSample (c, (pos + i) % sound.getNumSamples()));
            pos = (pos + 400) % sound.getNumSamples();
            p->processBlock (b, midi);
        }
    }
    void play (double seconds) { for (int i = 0; i < (int) (seconds * 60.0); ++i) { audio(); ed.stepFrame (1.0 / 60.0); } }
    void paint()
    {
        juce::Graphics g (image);
        g.addTransform (juce::AffineTransform::scale (2.0f));
        ed.paintEntireComponent (g, true);
    }
    /** Pixels that are clearly purple. */
    int purple()
    {
        paint();
        const juce::Image::BitmapData bd (image, juce::Image::BitmapData::readOnly);
        int n = 0;
        for (int y = 0; y < bd.height; ++y)
            for (int x = 0; x < bd.width; ++x)
            {
                const auto c = bd.getPixelColour (x, y);
                if (c.getBlue() > c.getGreen() + 20 && c.getRed() > c.getGreen() + 8) ++n;
            }
        return n;
    }
};

static Buffer playing() { return signals::mix (signals::guitar (48000.0, 2), signals::noise (signals::Noise::emi, 48000.0, 8.0, -58.0f, 2)); }

/** Gestures, live words, colours and the time per frame. Alone: --editor. */
static void testEditor()
{
    std::cout << "Editor: gestures, live words, colours\n";
    {
        Window w ({}, playing());
        const int tried = st::testing::checkGestures (w.ed, [] (bool ok, const juce::String& what) { check (ok, what); });
        check (tried == 3, "three knobs in the window, found " + juce::String (tried));
        st::testing::checkCard (*w.p, [] (bool ok, const juce::String& what) { check (ok, what); });

        // the threshold line: Cmd- and Alt-click reset anywhere on it, a double-click types beside its pill
        auto& view = w.ed.getLevelView();
        auto& threshold = w.p->param (ids::threshold);
        for (float x : { 20.0f, view.handleBounds().getCentreX() })
        {
            auto at = [&] { w.ed.stepFrame (1.0); return juce::Point<float> (x, view.handleBounds().getCentreY()); };
            for (int mod : { (int) juce::ModifierKeys::commandModifier, (int) juce::ModifierKeys::altModifier })
            {
                setParam (*w.p, ids::threshold, -31.0f);
                st::testing::click (view, at(), mod);
                check (std::abs (threshold.getValue() - threshold.getDefaultValue()) < 1.0e-5f, "threshold line: Cmd / Alt-click resets");
            }
            setParam (*w.p, ids::threshold, -31.0f);
            st::testing::doubleClick (view, at());
            check (std::abs (getParam (*w.p, ids::threshold) + 31.0f) < 0.06f, "threshold line: a double-click changes nothing");
            view.mouseDown (st::testing::mouseEvent (view, at(), 3));
            view.mouseUp (st::testing::mouseEvent (view, at(), 3));
            auto* field = st::testing::openField (view);
            check (field != nullptr, "threshold line: a double-click opens a text field, and a third click leaves it open");
            if (field != nullptr)
            {
                const auto pill = view.handleBounds();
                check (view.getLocalBounds().contains (field->getBounds()) && std::abs ((float) field->getBounds().getCentreX() - pill.getCentreX()) <= 1.0f
                           && std::abs ((float) field->getBounds().getBottom() - pill.getY()) < 2.5f, "the field is where the value stands");
                field->setText ("-42.5", false);
                if (field->onReturnKey) field->onReturnKey();
                check (std::abs (getParam (*w.p, ids::threshold) + 42.5f) < 0.06f, "threshold line: the typed value is set");
                check (w.p->undoManager.getUndoDescription() == "Threshold  -42.5 dB", "as a step of its own: " + w.p->undoManager.getUndoDescription());
                st::pumpMessages (0.02);
                check (st::testing::openField (view) == nullptr, "and the field is gone");
            }
            st::testing::checkUntouchedField (view, at(), threshold, [] (bool ok, const juce::String& what) { check (ok, what); });
            st::pumpMessages (0.02);
        }
        for (float db : { limits::thresholdMin, limits::thresholdMax })
        {
            setParam (*w.p, ids::threshold, db);
            w.ed.stepFrame (1.0);
            st::testing::doubleClick (view, view.handleBounds().getCentre());
            auto* field = st::testing::openField (view);
            check (field != nullptr && view.getLocalBounds().contains (field->getBounds()) && ! field->getBounds().toFloat().reduced (2.0f).intersects (view.handleBounds()), "the field has room at " + f1 (db) + " dB");
            if (field != nullptr) field->onEscapeKey();
            st::pumpMessages (0.02);
        }

        // Delta: a click switches it, held down it only listens
        auto& delta = w.p->param (ids::delta);
        juce::Component* chip = nullptr;
        const std::function<void (juce::Component&)> find = [&] (juce::Component& c)
        {
            if (auto* t = dynamic_cast<st::ToggleChip*> (&c); t != nullptr && &t->getParameter() == &delta) chip = t;
            for (auto* child : c.getChildren()) find (*child);
        };
        find (w.ed);
        check (chip != nullptr, "Delta is in the window");
        if (chip != nullptr)
        {
            const auto e = st::testing::mouseEvent (*chip, chip->getLocalBounds().toFloat().getCentre());
            w.p->undoManager.takeValues();
            w.p->undoManager.clearUndoHistory();
            chip->mouseDown (e);
            const bool heard = delta.getValue() > 0.5f;
            juce::Thread::sleep (400);
            chip->mouseUp (e);
            check (heard && delta.getValue() < 0.5f && ! w.p->undoManager.canUndo(), "Delta held down: on until it is released, which is no undo step");
            chip->mouseDown (e);
            chip->mouseUp (e);
            check (delta.getValue() > 0.5f && w.p->undoManager.canUndo(), "a click leaves it on");
            chip->mouseDown (e);
            juce::Thread::sleep (400);
            chip->mouseUp (e);
            check (delta.getValue() < 0.5f, "held while it is on: off afterwards");
        }

        // dragging: one dB per dB on the scale, Shift is five times finer, the ends hold
        auto drag = [&] (float from, float dy, int mods)
        {
            setParam (*w.p, ids::threshold, from);
            w.ed.stepFrame (1.0);
            const auto start = view.handleBounds().getCentre();
            view.mouseDown (st::testing::mouseEvent (view, start, 1, mods));
            view.mouseDrag (st::testing::mouseEvent (view, start.translated (0.0f, dy), 1, mods));
            view.mouseUp (st::testing::mouseEvent (view, start.translated (0.0f, dy), 1, mods));
            return getParam (*w.p, ids::threshold) - from;
        };
        const float coarse = drag (-50.0f, -40.0f, 0), fine = drag (-50.0f, -40.0f, juce::ModifierKeys::shiftModifier);
        check (coarse > 9.0f && coarse < 12.0f, "threshold drag: 40 px = " + f1 (coarse));
        check (std::abs (fine - coarse * 0.2f) < 0.15f, "threshold drag with Shift: " + f1 (fine));
        drag (-50.0f, -2000.0f, 0);
        check (std::abs (getParam (*w.p, ids::threshold) - limits::thresholdMax) < 0.01f, "threshold drag stops at the top");
        drag (-50.0f, 2000.0f, 0);
        check (std::abs (getParam (*w.p, ids::threshold) - limits::thresholdMin) < 0.01f, "threshold drag stops at the bottom");
        {
            // Shift in the middle of a drag: no jump, and the drag is one undo step
            setParam (*w.p, ids::threshold, -50.0f);
            w.ed.stepFrame (1.0);
            const auto start = view.handleBounds().getCentre();
            auto move = [&] (float dy, int mods) { view.mouseDrag (st::testing::mouseEvent (view, start.translated (0.0f, dy), 1, mods)); return getParam (*w.p, ids::threshold); };
            view.mouseDown (st::testing::mouseEvent (view, start));
            const float before = move (-40.0f, 0), held = move (-40.0f, juce::ModifierKeys::shiftModifier), further = move (-80.0f, juce::ModifierKeys::shiftModifier);
            check (std::abs (held - before) < 0.01f && std::abs (further - held - 0.2f * coarse) < 0.11f, "Shift in the middle of a drag: " + f1 (before) + ", " + f1 (held) + ", " + f1 (further));
            view.mouseUp (st::testing::mouseEvent (view, start.translated (0.0f, -80.0f)));
            check (w.p->undoManager.getUndoDescription().startsWith ("Threshold  -"), "the step says what it set: " + w.p->undoManager.getUndoDescription());
            w.p->undoLastStep();
            check (std::abs (getParam (*w.p, ids::threshold) + 50.0f) < 0.01f, "a drag is one undo step");
        }
        {
            // the wheel: 0.2 dB a notch, as far as it turns although the line leaves the pointer behind, and one undo step
            auto turn = [&] (float dy, int times, int mods = 0, bool reversed = false, bool inertial = false)
            {
                setParam (*w.p, ids::threshold, -50.0f);
                w.ed.stepFrame (1.0);
                w.p->undoManager.clearUndoHistory();
                st::WheelTurn::endAny();
                const auto e = st::testing::mouseEvent (view, view.handleBounds().getCentre(), 1, mods);
                for (int i = 0; i < times; ++i) view.mouseWheelMove (e, { 0.0f, dy, reversed, inertial, inertial });
                return getParam (*w.p, ids::threshold) + 50.0f;
            };
            constexpr float notch = 60.0f / 256.0f;     // what Windows sends, always
           #if JUCE_WINDOWS
            constexpr float slow = notch;               // (less is a piece of one there, from a touchpad)
           #else
            constexpr float slow = 0.02f;               // a wheel turned slowly: how much it is doesn't matter
           #endif
            const float up = turn (notch, 1), down = turn (-slow, 1), reversed = turn (-notch, 1, 0, true), fine = turn (notch, 8, juce::ModifierKeys::shiftModifier), after = turn (notch, 5, 0, false, true);
            check (std::abs (up - 0.2f) < 0.01f && std::abs (down + 0.2f) < 0.01f && std::abs (reversed - 0.2f) < 0.01f, "a notch on the threshold line is 0.2 dB: " + f1 (up) + ", " + f1 (down) + ", " + f1 (reversed));
            check (fine > 0.3f && fine < 0.9f && std::abs (after) < 0.01f, "the wheel with Shift: " + f1 (fine) + ", and nothing after the fingers have left: " + f1 (after));
            const float far = turn (notch, 60);
            check (std::abs (far - 12.0f) < 0.05f, "60 notches move the line by " + f1 (far) + " dB");
            w.p->undoLastStep();
            check (std::abs (getParam (*w.p, ids::threshold) + 50.0f) < 0.01f, "one turn of the wheel is one undo step");
            auto e = st::testing::mouseEvent (view, { 20.0f, view.handleBounds().getCentreY() + 40.0f });
            st::WheelTurn::endAny();
            view.mouseWheelMove (e, { 0.0f, notch, false, false, false });
            check (std::abs (getParam (*w.p, ids::threshold) + 50.0f) < 0.01f, "beside the line the wheel does nothing");
        }
        {
            // the wheel as it comes from the system: after every event JUCE reports the resting mouse once more, and the line leaves it behind
            w.ed.setVisible (true);
            w.ed.addToDesktop (juce::ComponentPeer::windowIsTemporary);
            auto turn = [&] (juce::Point<float> at, int notches, int mods = 0, float dy = 0.25f)
            {
                const juce::ScopedValueSetter<juce::ModifierKeys> keys (juce::ModifierKeys::currentModifiers, juce::ModifierKeys (mods));
                const auto place = w.ed.getLocalPoint (&view, at);
                for (int i = 0; i < notches; ++i)
                {
                    const auto shaken = place.translated ((float) (i % 3) - 1.0f, 0.0f);       // a hand is never quite still
                    w.ed.getPeer()->handleMouseWheel (juce::MouseInputSource::InputSourceType::mouse, shaken, juce::Time::currentTimeMillis(), { 0.0f, dy, false, false, false });
                    st::pumpMessages (0.005);
                    w.ed.stepFrame (1.0 / 60.0);
                }
                return getParam (*w.p, ids::threshold);
            };
            const float strength = getParam (*w.p, ids::strength), release = getParam (*w.p, ids::release);
            for (float x : { 20.0f, view.handleBounds().getCentreX() })
                for (auto [mods, db] : { std::pair { 0, 12.0f }, std::pair { (int) juce::ModifierKeys::commandModifier, 12.0f }, std::pair { (int) juce::ModifierKeys::altModifier, 12.0f },
                                         std::pair { (int) juce::ModifierKeys::shiftModifier, 6.0f } })      // (its own steps are 0.1 dB, and a notch always moves it)
                    for (float way : { 1.0f, -1.0f })
                    {
                        setParam (*w.p, ids::threshold, -50.0f);
                        w.ed.stepFrame (1.0);
                        w.p->undoManager.clearUndoHistory();
                        st::WheelTurn::endAny();
                        const juce::Point<float> at { x, view.handleBounds().getCentreY() };
                        const float to = turn (at, 60, mods, 0.25f * way);
                        check (std::abs (to + 50.0f - way * db) < 0.06f, "60 notches under a resting mouse, keys " + juce::String (mods) + ": " + f1 (to));
                        w.p->undoLastStep();
                        check (std::abs (getParam (*w.p, ids::threshold) + 50.0f) < 0.01f && ! w.p->undoManager.canUndo(), "one undo step");
                    }
            setParam (*w.p, ids::threshold, -50.0f);
            w.ed.stepFrame (1.0);
            st::WheelTurn::endAny();
            const auto from = juce::Point<float> (200.0f, view.handleBounds().getCentreY());
            const float up = turn (from, 20), beside = turn (from.translated (0.0f, 30.0f), 3), again = turn ({ 200.0f, view.handleBounds().getCentreY() }, 1);
            check (std::abs (up + 46.0f) < 0.06f && std::abs (beside - up) < 0.01f && std::abs (again - up - 0.2f) < 0.01f, "the pointer moves away: nothing; back on the line: at once (" + f1 (up) + ", " + f1 (beside) + ", " + f1 (again) + ")");
            check (juce::exactlyEqual (strength, getParam (*w.p, ids::strength)) && juce::exactlyEqual (release, getParam (*w.p, ids::release)), "no knob has moved");
            w.ed.removeFromDesktop();
        }
    }
    {
        // a right-click on the line asks for the threshold's menu and moves nothing (the window goes before a menu could open)
        struct Host : juce::AudioProcessorEditorHostContext
        {
            std::unique_ptr<juce::HostProvidedContextMenu> getContextMenuForParameter (const juce::AudioProcessorParameter* p) const override { asked.add (p); return {}; }
            mutable juce::Array<const juce::AudioProcessorParameter*> asked;
        } host;
        Window w ({}, playing());
        w.ed.setHostContext (&host);
        auto& view = w.ed.getLevelView();
        const float before = getParam (*w.p, ids::threshold);
        auto press = [&] (juce::Point<float> at)
        {
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys::rightButtonModifier, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &view, &view, now, at, now, 1, false);
            view.mouseDown (e);
            view.mouseDrag (e.withNewPosition (at.translated (0.0f, 30.0f)));
            view.mouseUp (e);
        };
        const auto pill = view.handleBounds().getCentre();
        press (pill);
        press ({ 20.0f, pill.y });
        check (host.asked.size() == 2 && host.asked[0] == &w.p->param (ids::threshold) && host.asked[1] == host.asked[0], "a right-click on the threshold line opens the threshold's menu");
        press ({ 20.0f, pill.y + 40.0f });
        check (host.asked.size() == 2 && juce::exactlyEqual (getParam (*w.p, ids::threshold), before) && ! w.p->undoManager.canUndo(), "beside it nothing, and nothing has moved");
    }
    // the host hears as many ends of a gesture as beginnings, also if the window closes in the middle of a drag
    for (int how : { 0, 1, 2 })
    {
        Window w ({}, playing());
        struct Heard : juce::AudioProcessorListener
        {
            void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
            void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails&) override {}
            void audioProcessorParameterChangeGestureBegin (juce::AudioProcessor*, int) override { ++begun; }
            void audioProcessorParameterChangeGestureEnd (juce::AudioProcessor*, int) override { ++ended; }
            int begun = 0, ended = 0;
        } heard;
        w.p->addListener (&heard);
        auto& view = w.ed.getLevelView();
        const auto at = view.handleBounds().getCentre();
        if (how == 2) st::testing::click (view, at, juce::ModifierKeys::commandModifier);
        else
        {
            view.mouseDown (st::testing::mouseEvent (view, at));
            for (int i = 1; i < 10; ++i) view.mouseDrag (st::testing::mouseEvent (view, at.translated (0.0f, (float) -i)));
            check (heard.begun == 1 && heard.ended == 0, "the line is held");
            if (how == 0) view.mouseUp (st::testing::mouseEvent (view, at.translated (0.0f, -9.0f)));
            else w.owned.reset();
        }
        check (heard.begun == 1 && heard.ended == 1, juce::String (how == 0 ? "a drag of the line" : how == 1 ? "the window closes during a drag of the line" : "a reset of the line") + ": "
                   + juce::String (heard.begun) + " gesture begun, " + juce::String (heard.ended) + " ended");
        w.p->removeListener (&heard);
    }
    {
        // the word and the number take turns calmly, also while the threshold sits right in the noise
        for (float threshold : { -50.0f, -55.0f, -56.0f, -57.0f, -57.5f, -58.0f, -59.0f })
        {
            auto p = make ({ { ids::threshold, threshold } }, 48000.0, 400, 2);
            LiveReadout live (*p);
            const auto di = playing();
            juce::MidiBuffer midi;
            int sinceChange = 0, shortest = 1 << 20, changes = 0;
            bool was = false;
            for (int frame = 0; frame * 800 + 800 <= di.getNumSamples(); ++frame, ++sinceChange)
            {
                Buffer b (2, 800);
                for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, di, c, frame * 800, 800);
                Buffer first (b.getArrayOfWritePointers(), 2, 0, 400), second (b.getArrayOfWritePointers(), 2, 400, 400);
                p->processBlock (first, midi);
                p->processBlock (second, midi);
                live.tick (1.0 / 60.0);
                const bool now = live.getText().word > 25;
                if (now != was) { if (changes++ > 0) shortest = juce::jmin (shortest, sinceChange); sinceChange = 0; was = now; }
            }
            check ((changes >= 2 || threshold < -54.0f) && shortest >= 15, "Playing stays readable at " + f1 (threshold) + ": shortest " + juce::String (shortest) + " frames, " + juce::String (changes) + " changes");
        }
    }
    {
        Window removing ({}, signals::noise (signals::Noise::emi, 48000.0, 4.0, -60.0f, 2));
        removing.play (3.0);
        const int n = removing.purple();
        check (n > 20000, "noise being removed shows in purple: " + juce::String (n));
    }
    for (int c = 0; c < 3; ++c)
    {
        Buffer silence (2, 48000);
        silence.clear();
        Window w (c == 0 ? Values {} : c == 1 ? Values { { ids::threshold, -90.0f } } : Values { { ids::strength, 0.0f } }, c == 0 ? silence : playing());
        w.play (c == 2 ? 0.5 : 3.0);   // with Strength at 0 only until the noise floor and its purple line are found
        const bool learned = w.p->getDenoiser().getNoiseFloorDb() > -96.0f;
        const int n = w.purple();
        check (learned || n == 0, juce::String (c == 0 ? "silence" : c == 1 ? "threshold at -90 dB" : "strength 0") + ": no purple while nothing is removed, found " + juce::String (n));
        check (! learned || c == 2, "nothing learned");
    }
}

/** The level picture only computes what it has to: it must look like the plain version, which computes every pixel. */
static void testPicture()
{
    std::cout << "The level picture against the plain one\n";
    struct Canvas : juce::Component
    {
        std::function<void (juce::Graphics&, const juce::Component&)> draw;
        void paint (juce::Graphics& g) override { draw (g, *this); }
    };
    constexpr int w = 768, h = 387;
    juce::Component window;
    Canvas canvas;
    window.setSize (w + 3, h + 40);
    window.addAndMakeVisible (canvas);
    canvas.setBounds (0, 37, w, h);

    // levels of every kind: notes over noise, steep peaks, nothing but noise, anything at all, a pause that has just begun
    auto history = std::make_unique<st::LevelHistory>();
    st::HistoryReader reader (*history, 4096, 600.0f);
    juce::Random rng (7);
    auto push = [&] (int kind, int count)
    {
        for (int i = 0; i < count; ++i)
        {
            const float note = -8.0f - 0.16f * (float) (i % 310), noise = -58.0f + 1.5f * rng.nextFloat();
            float in = -120.0f, out = -120.0f, gr = 0.0f;
            if (kind == 0) { in = juce::jmax (note, noise); gr = in > -50.0f ? 0.0f : -40.0f * juce::jmin (1.0f, (float) (i % 310 - 262) / 20.0f); }
            else if (kind == 1) { in = i % 31 < 2 ? -3.0f - 20.0f * rng.nextFloat() : -90.0f; gr = in < -50.0f ? -30.0f : 0.0f; }
            else if (kind == 2) { in = noise; gr = -45.0f; }
            else if (kind == 3) { in = -100.0f * rng.nextFloat(); gr = -60.0f * rng.nextFloat(); }
            out = juce::jmax (-120.0f, in + gr);
            history->push ({ in, out, gr, in });
        }
        reader.update();
    };

    stdn::LevelRaster raster;            // the same two all the way: they must not be confused by what they drew before
    plain::PlainLevelRaster reference;
    double position = 0.0, fpp = 1.0;
    LevelRaster::Layout l;
    l.area = { 0.0f, 0.0f, 758.8f, 386.7f };
    l.zeroY = 23.9f;
    l.pxPerDb = 3.78f;
    l.fadeFrom = 285.0f;
    l.leftFade = 68.0f;
    l.rightFade = 30.0f;
    l.unit = style::u (1.0f);
    l.noise = style::noiseColour();

    int worst = 0, pictures = 0;
    juce::int64 off = 0;
    auto compare = [&] (float scale)
    {
        auto picture = [&] (bool plainly)
        {
            canvas.draw = [&, plainly] (juce::Graphics& g, const juce::Component& c)
            {
                if (plainly) { reference.set (reader, position, fpp, l); reference.draw (g, c); }
                else { raster.set (reader, position, position, fpp, l); raster.draw (g, c); }
            };
            juce::Image image (juce::Image::ARGB, juce::roundToInt (scale * (float) w), juce::roundToInt (scale * (float) (h + 37)), true);
            juce::Graphics g (image);
            g.fillAll (st::Theme::get().bg1);
            g.addTransform (juce::AffineTransform::translation (0.0f, 37.0f).scaled (scale));
            canvas.paint (g);
            return image;
        };
        const auto a = picture (false), b = picture (true);
        const juce::Image::BitmapData x (a, juce::Image::BitmapData::readOnly), y (b, juce::Image::BitmapData::readOnly);
        int most = 0;
        for (int row = 0; row < x.height; ++row)
            for (int i = 0; i < 4 * x.width; ++i)
            {
                const int diff = std::abs ((int) x.getLinePointer (row)[i] - (int) y.getLinePointer (row)[i]);
                most = juce::jmax (most, diff);
                if (diff > 2) ++off;
            }
        worst = juce::jmax (worst, most);
        ++pictures;
        return most;
    };

    for (int kind : { 4, 0, 1, 2, 3, 4, 0 })
        for (int stretch = 0; stretch < 4; ++stretch)
        {
            push (kind, stretch == 0 ? 90 : stretch == 1 ? 700 : 1700);
            for (float threshold : { -50.0f, -90.0f, -70.0f, -38.0f, -20.0f, 0.0f })
            {
                l.waterY = l.zeroY - threshold * l.pxPerDb;
                const double seconds = (double) (2 << rng.nextInt (4));
                fpp = seconds * 250.0 / (double) l.area.getWidth();
                position = (double) reader.end() - 3.0 - 5.0 * rng.nextDouble();
                const float scale = std::array { 1.0f, 1.2f, 1.5f, 2.0f }[(size_t) rng.nextInt (4)];
                const int most = compare (scale);
                check (most <= 6, "the picture is the plain one: kind " + juce::String (kind) + ", threshold " + f1 (threshold) + ", " + f1 ((float) seconds) + " s, scale " + f1 (scale)
                                      + ": off by " + juce::String (most));
            }
        }
    std::cout << "  " << pictures << " pictures, at most " << worst << " of 255 off, " << off << " values by more than 2\n";
}

/** The window keeps pictures of what stands still. Whatever changes, it must look as if everything were drawn anew. */
static void testStoredPictures()
{
    std::cout << "Stored pictures of the window\n";
    Window w ({}, playing());
    auto& ed = w.ed;
    auto& view = ed.getLevelView();
    auto picture = [&ed] (float scale)
    {
        juce::Image image (juce::Image::ARGB, juce::roundToInt (scale * (float) ed.getWidth()), juce::roundToInt (scale * (float) ed.getHeight()), true);
        juce::Graphics g (image);
        g.addTransform (juce::AffineTransform::scale (scale));
        ed.paintEntireComponent (g, true);
        return image;
    };
    auto same = [&] (const juce::String& after)
    {
        // as in a window: a picture every other frame while things move, then it stands still
        for (int i = 0; i < 60; ++i)
        {
            w.audio();
            ed.stepFrame (1.0 / 60.0);
            if (i % 2 == 0 || i > 56) picture (2.0f);
        }
        st::pumpMessages (0.03);           // (the header learns of a new preset by a message)
        for (const float scale : { 2.0f, 1.5f })   // first the pictures kept above; then a scale where parts lie on half a pixel
        {
            for (int i = 0; i < 2; ++i) picture (scale);
            const auto kept = picture (scale);
            picture (1.7f);                   // another pixel scale: everything that was kept is dropped
            const auto anew = picture (scale);
            const juce::Image::BitmapData a (kept, juce::Image::BitmapData::readOnly), b (anew, juce::Image::BitmapData::readOnly);
            int most = 0, count = 0;
            const int limit = scale < 2.0f ? 16 : 4;   // (there the dial's base is resampled, and a row halfway between two may round the other way)
            juce::Point<int> where;
            for (int y = 0; y < a.height; ++y)
                for (int x = 0; x < a.width; ++x)
                    for (int c = 0; c < 4; ++c)
                    {
                        const int diff = std::abs ((int) a.getPixelPointer (x, y)[c] - (int) b.getPixelPointer (x, y)[c]);
                        if (diff > limit) ++count;
                        if (diff > most) { most = diff; where = { x, y }; }
                    }
            if (count > 0) st::testing::saveDifference (kept, anew, where, after);
            check (st::testing::onlyRounding (count, kept, anew), "kept pictures are up to date after: " + after + " (" + juce::String (count) + " values differ at scale " + juce::String (scale, 1)
                                   + ", at most by " + juce::String (most) + " at " + where.toString() + ")");
        }
        for (int i = 0; i < 2; ++i) picture (2.0f);   // kept again: the next change must not find an empty place
    };
    auto point = [] (juce::Component& c, juce::Point<float> at)
    {
        const auto e = st::testing::mouseEvent (c, at).withNewPosition (at);
        c.mouseEnter (e);
        c.mouseMove (e);
    };

    w.play (4.5);                                                    same ("opening");
    setParam (*w.p, ids::threshold, -31.0f);                         same ("a threshold");
    setParam (*w.p, ids::threshold, 0.0f);                           same ("a threshold at the top, its value below the line");
    setParam (*w.p, ids::threshold, -57.0f);                         same ("a threshold in the noise, over the floor's label");
    point (view, view.handleBounds().getCentre());                   same ("pointing at the threshold");
    const auto start = view.handleBounds().getCentre();
    view.mouseDown (st::testing::mouseEvent (view, start));
    view.mouseDrag (st::testing::mouseEvent (view, start.translated (0.0f, -40.0f)));
                                                                     same ("dragging the threshold");
    view.mouseUp (st::testing::mouseEvent (view, start.translated (0.0f, -40.0f)));
    point (view, { 100.0f, 20.0f });                                 same ("letting go of it");
    point (ed.getDial(), ed.getDial().getDialBounds().getCentre());  same ("pointing at the dial");
    ed.getDial().showTextEntry();                                    same ("typing a value on the dial");
    if (auto* field = st::testing::openField (ed.getDial()))
    {
        field->setText ("-42.5", false);
        if (field->onReturnKey) field->onReturnKey();
    }
                                                                     same ("the value typed");
    ed.getDial().mouseExit (st::testing::mouseEvent (ed.getDial(), {}));
    setParam (*w.p, ids::strength, 40.0f);                           same ("the strength");
    setParam (*w.p, ids::release, 300.0f);                           same ("the release");
    view.setSeconds (8.0f);                                          same ("the time on show");
    w.p->presets.loadPreset (2);                                     same ("a preset");
    setParam (*w.p, ids::bypass, 1.0f);                              same ("bypass");
    setParam (*w.p, ids::bypass, 0.0f);                              same ("no bypass");
    ed.setSize (StDnEditor::designWidth * 3 / 4, StDnEditor::designHeight * 3 / 4);
                                                                     same ("a smaller window");
    setParam (*w.p, ids::threshold, -20.0f);                         same ("a threshold in the smaller window");
    ed.setSize (StDnEditor::designWidth * 13 / 10, StDnEditor::designHeight * 13 / 10);
                                                                     same ("a larger window");
    w.silent = true;                                                 same ("the music stopping");
    w.play (7.0);                                                    same ("silence");
    w.silent = false;                                                same ("music again");
}

/** In silence nothing in the window may ask to be drawn once the history has run out. */
static void testRest()
{
    std::cout << "The window at rest\n";
    struct Count : juce::CachedComponentImage
    {
        int& paints;
        explicit Count (int& n) : paints (n) {}
        void paint (juce::Graphics&) override {}
        bool invalidateAll() override { ++paints; return true; }
        bool invalidate (const juce::Rectangle<int>&) override { ++paints; return true; }
        void releaseResources() override {}
    };
    int repaints = 0;
    Window w ({}, playing());
    w.ed.setVisible (true);
    w.ed.setCachedComponentImage (new Count (repaints));   // told of every repaint of anything in it
    w.play (1.0);
    check (repaints > 50, "it moves while it plays: " + juce::String (repaints) + " repaints in a second");
    w.silent = true;
    w.play (12.0);
    repaints = 0;
    w.play (3.0);
    check (repaints == 0, "it rests in silence: " + juce::String (repaints) + " repaints in three seconds");
    w.silent = false;
    w.play (0.5);
    check (repaints > 20, "it wakes up with the music: " + juce::String (repaints) + " repaints in half a second");
}

/** What one frame of the whole window costs at 2x while audio runs (the worst case: a host repaints only what changed). */
static void testFrameTime()
{
    Window w ({}, playing());
    w.play (4.5);
    w.paint();
    std::vector<double> whole, tick;
    for (int i = 0; i < 480; ++i)
    {
        w.audio();
        const auto t0 = juce::Time::getMillisecondCounterHiRes();
        w.ed.stepFrame (1.0 / 60.0);
        const auto t1 = juce::Time::getMillisecondCounterHiRes();
        w.paint();
        whole.push_back (juce::Time::getMillisecondCounterHiRes() - t0);
        tick.push_back (t1 - t0);
    }
    std::sort (whole.begin(), whole.end());
    std::sort (tick.begin(), tick.end());
    auto at = [] (const std::vector<double>& v, double part) { return v[(size_t) (part * (double) (v.size() - 1))]; };
    juce::String load;
   #if ! JUCE_WINDOWS
    double now[1] = {};
    if (getloadavg (now, 1) == 1) load = ", machine load " + juce::String (now[0], 1);
   #endif
    std::cout << "  Frame (whole window, 2x): median " << juce::String (at (whole, 0.5), 2) << " ms, 95 % " << juce::String (at (whole, 0.95), 2)
              << " ms, of which the update " << juce::String (at (tick, 0.5), 2) << " ms" << load << "\n";
}

//==============================================================================
static void writeWav (const juce::File& file, const Buffer& b, double sr)
{
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (file), sr, (unsigned) b.getNumChannels(), 24, {}, 0));
    w->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
}

static int render (const juce::StringArray& args)
{
    const int at = args.indexOf ("--render");
    juce::WavAudioFormat wav;
    const auto cwd = juce::File::getCurrentWorkingDirectory();
    std::unique_ptr<juce::AudioFormatReader> rd (wav.createReaderFor (new juce::FileInputStream (cwd.getChildFile (args[at + 1])), true));
    if (rd == nullptr) { std::cout << "can't read " << args[at + 1] << "\n"; return 1; }
    Buffer in (juce::jlimit (1, 2, (int) rd->numChannels), (int) rd->lengthInSamples);
    rd->read (&in, 0, in.getNumSamples(), 0, true, true);
    Values values;
    for (int i = at + 3; i < args.size(); ++i)
        values.push_back ({ args[i].upToFirstOccurrenceOf ("=", false, false), args[i].fromFirstOccurrenceOf ("=", false, false).getFloatValue() });
    auto p = make (values, rd->sampleRate, 512, in.getNumChannels());
    writeWav (cwd.getChildFile (args[at + 2]), run (*p, in), rd->sampleRate);
    return 0;
}

static int demo (const juce::File& dir)
{
    dir.createDirectory();
    const auto in = signals::mix (signals::guitar (48000.0), signals::noise (signals::Noise::emi, 48000.0, 8.0, -54.0f));
    auto p = make ({ { ids::threshold, -46.0f } });
    const auto out = run (*p, in);
    writeWav (dir.getChildFile ("di-before.wav"), in, 48000.0);
    writeWav (dir.getChildFile ("di-after.wav"), out, 48000.0);
    writeWav (dir.getChildFile ("amp-before.wav"), signals::amp (in, 48000.0), 48000.0);
    writeWav (dir.getChildFile ("amp-after.wav"), signals::amp (out, 48000.0), 48000.0);
    return 0;
}

int runSnapshots (int argc, char** argv);   // Snapshots.cpp
int runStateCompat (int& numChecks);         // StateCompat.cpp

int main (int argc, char** argv)
{
    juce::StringArray args (argv + 1, argc - 1);
    if (args.contains ("--load"))
    {
        // processor time while it plays, as a DAW's meter shows it (options: st_load.h)
        juce::ScopedJuceInitialiser_GUI gui;
        StDnProcessor p;
        return st::runLoadTool (p, args, {
            { "busy", [&p] { p.presets.loadPreset (2); p.uiState.setProperty ("displaySeconds", 16.0, nullptr); } },
            { "multiview", [&p]
              {
                  p.presets.loadPreset (0);
                  p.uiState.setProperty ("displaySeconds", 4.0, nullptr);
                  juce::Timer::callAfterDelay (300, [&p] { if (auto* ed = dynamic_cast<StDnEditor*> (p.getActiveEditor())) ed->openMultiView(); });
              } } });
    }
    if (args.contains ("--snapshot")) return runSnapshots (argc, argv);
    juce::ScopedJuceInitialiser_GUI gui;
    int compatChecks = 0;
    if (args.contains ("--state-compat")) return runStateCompat (compatChecks) == 0 ? 0 : 1;
    if (args.contains ("--render")) return render (args);
    if (args.contains ("--demo")) return demo (juce::File::getCurrentWorkingDirectory().getChildFile (args[args.indexOf ("--demo") + 1]));
    if (args.contains ("--picture")) { testPicture(); testStoredPictures(); testRest(); return failures == 0 ? 0 : 1; }
    testEditor();
    testPicture();
    testStoredPictures();
    testRest();
    testFrameTime();
    if (args.contains ("--editor")) return failures == 0 ? 0 : 1;
    testTransparency();
    testNoise();
    testGuitar();
    testSmoothness();
    testProfile();
    testStress();
    failures += runStateCompat (compatChecks);
    std::cout << (failures == 0 ? "ALL PASSED" : juce::String (failures) + " FAILURES") << "\n";
    return failures == 0 ? 0 : 1;
}
