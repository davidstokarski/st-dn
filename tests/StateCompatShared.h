// What fixtures/capture/capture.mm (hosts the released plug-in) and StateCompat.cpp (the current code) both do to make the
// reference sound. Changing anything here makes the references in fixtures/ useless.
#pragma once

namespace compat
{

struct RenderSpec
{
    const char* name;
    const char* state;
    double rate;
    int block, channels;
    bool automation;      // parameters move while it plays
    bool cold;            // loaded before playback is set up for the first time, as a project opens; else into a running instance
    bool badInput;        // a few broken samples (NaN, infinity, far too loud)
};

inline const std::vector<RenderSpec>& renderSpecs()
{
    static const std::vector<RenderSpec> specs
    {
        { "default",            "default",         48000.0, 512, 2, false, false, false },
        { "default_mono",       "default",         48000.0, 512, 1, false, false, false },
        { "default_cold",       "default",         48000.0, 512, 2, false, true,  false },
        { "audible",            "dense_audible",   48000.0, 512, 2, false, false, false },
        { "audible_44k_333",    "dense_audible",   44100.0, 333, 2, false, false, false },
        { "audible_96k_1024",   "dense_audible",   96000.0, 1024, 2, false, false, false },
        { "audible_44k_mono",   "dense_audible",   44100.0, 128, 1, false, false, false },
        { "audible_48k_64",     "dense_audible",   48000.0, 64, 2, false, false, false },
        { "audible_bad_input",  "dense_audible",   48000.0, 512, 2, false, false, true },
        { "automation",         "dense_audible",   48000.0, 512, 2, true,  false, false },
        { "automation_64",      "default",         48000.0, 64, 1, true,  false, false },
        { "bypassed",           "bypass",          48000.0, 512, 2, false, false, false },
        { "delta",              "delta",           48000.0, 512, 2, false, false, false },
        { "strength_0",         "strength_0",      48000.0, 512, 2, false, false, false },
        { "open",               "threshold_low",   48000.0, 512, 2, false, false, false },
        { "shut",               "threshold_high",  48000.0, 512, 2, false, false, false },
        { "learned",            "learned_stereo",  48000.0, 512, 2, false, false, false },
        { "learned_cold",       "learned_stereo",  48000.0, 512, 2, false, true,  false },
        { "learned_cold_mono",  "learned_mono",    48000.0, 512, 1, false, true,  false },
        { "learned_mono_to_st", "learned_mono",    48000.0, 512, 2, false, true,  false },
        { "learned_st_to_mono", "learned_stereo",  44100.0, 512, 1, false, true,  false },
        { "learned_other",      "learned_other",   48000.0, 512, 2, false, true,  false },
        { "preset02",           "preset02",        48000.0, 512, 2, false, false, false },
        { "preset03",           "preset03",        48000.0, 512, 2, false, false, false },
        { "preset04",           "preset04",        48000.0, 512, 2, false, false, false },
        { "preset05",           "preset05",        48000.0, 512, 2, false, false, false },
        { "preset06",           "preset06",        48000.0, 512, 2, false, false, false },
        { "preset07",           "preset07",        48000.0, 512, 2, false, false, false },
        { "preset08",           "preset08",        48000.0, 512, 2, false, false, false },
        { "preset09",           "preset09",        48000.0, 512, 2, false, false, false },
        { "preset10",           "preset10",        48000.0, 512, 2, false, false, false },
        { "undo",               "undo",            48000.0, 512, 2, false, false, false },
        { "ab_b",               "ab_b",            48000.0, 512, 2, false, false, false },
        { "random0",            "random0",         48000.0, 512, 2, false, false, false },
        { "random1",            "random1",         48000.0, 512, 2, false, false, false },
        { "random2",            "random2",         48000.0, 512, 2, false, false, false },
        { "random3",            "random3",         48000.0, 512, 2, false, false, false },
    };
    return specs;
}

constexpr double kSeconds = 3.2;
inline int renderBlocks (const RenderSpec& s) { return juce::roundToInt (kSeconds * s.rate / s.block); }
/** One hash covers this many blocks (at least 1024 samples). */
inline int blocksPerHash (const RenderSpec& s) { return (1024 + s.block - 1) / s.block; }
inline int numHashes (const RenderSpec& s) { return (renderBlocks (s) + blocksPerHash (s) - 1) / blocksPerHash (s); }

/** The pieces kept as samples, in seconds: noise before the first note, inside a muted note, the noise after it turned down,
    a ringing chord, after the last note. */
constexpr double kKeptTimes[] = { 0.3, 0.83, 1.5, 2.1, 3.1 };
constexpr int kKeptSamples = 80;
constexpr int kKeptPieces = (int) std::size (kKeptTimes);

/** A guitar on a noisy pickup: 0.5 s of noise, four muted notes, a pause, a chord that rings out, 0.12 s of digital silence,
    noise, a soft last note. The second channel has less guitar and another, quieter noise. Computed in doubles and rounded
    to 2^-20, so that every compiler and CPU makes the same floats. */
inline juce::AudioBuffer<float> makeSignal (const RenderSpec& spec)
{
    const double sr = spec.rate, twoPi = juce::MathConstants<double>::twoPi;
    const int n = renderBlocks (spec) * spec.block;
    std::vector<double> guitar ((size_t) n, 0.0);
    juce::Random r (11);

    // a plucked string: a burst of noise going round a delay line that loses its highs
    auto pluck = [&] (double start, double length, double hz, double gain, double damping)
    {
        std::vector<double> line ((size_t) juce::roundToInt (sr / hz - 0.5));
        double lp = 0.0, last = 0.0;
        for (auto& v : line) { lp += 0.55 * ((r.nextFloat() * 2.0 - 1.0) - lp); v = lp; }
        const int s0 = (int) (start * sr), count = juce::jmin ((int) (length * sr), n - s0);
        const double fall = std::exp (-damping / sr);
        double level = gain;
        size_t w = 0;
        for (int i = 0; i < count; ++i)
        {
            const double v = line[w];
            line[w] = 0.998 * 0.5 * (v + last);
            last = v;
            w = (w + 1) % line.size();
            guitar[(size_t) (s0 + i)] += v * level * juce::jmin (1.0, i / (0.0005 * sr), (count - i) / (0.004 * sr));
            level *= fall;
        }
    };
    for (int k = 0; k < 4; ++k) pluck (0.5 + 0.15 * k, 0.11, 73.4, 0.5, 14.0);
    for (double hz : { 110.0, 164.8, 220.0 }) pluck (1.7, 0.68, hz, 0.2, 5.0);
    pluck (2.75, 0.2, 392.0, 0.02, 12.0);

    juce::AudioBuffer<float> b (spec.channels, n);
    double phase = 0.0, pulse = 0.0;
    for (int i = 0; i < n; ++i)
    {
        const double t = i / sr, hum = std::sin (twoPi * 60.0 * t) + 0.25 * std::sin (twoPi * 180.0 * t + 0.4);
        phase += 120.0 / sr;
        if (phase >= 1.0) { phase -= 1.0; pulse = std::fmod (t * 60.0, 1.0) < 0.5 ? 1.0 : -1.0; }
        else pulse *= 1.0 - 4000.0 / sr;
        const double hiss[2] = { r.nextFloat() * 2.0 - 1.0, r.nextFloat() * 2.0 - 1.0 };
        const bool empty = t >= 2.4 && t < 2.52;
        for (int c = 0; c < spec.channels; ++c)
        {
            const double noise = c == 0 ? 0.0006 * hum + 0.0007 * pulse + 0.00012 * hiss[0] : 0.0003 * hum + 0.00045 * hiss[1];
            const double v = empty ? 0.0 : guitar[(size_t) i] * (c == 0 ? 1.0 : 0.6) + noise;
            b.setSample (c, i, (float) (std::floor (v * 1048576.0 + 0.5) / 1048576.0));
        }
    }
    if (spec.badInput)
        for (int c = 0; c < spec.channels; ++c)
        {
            b.setSample (c, (int) (0.40 * sr), std::numeric_limits<float>::quiet_NaN());
            b.setSample (c, (int) (1.30 * sr), std::numeric_limits<float>::infinity());
            b.setSample (c, (int) (1.45 * sr), 50.0f);
        }
    return b;
}

/** Automation before block `b`: calls set (parameter ID, normalised value). */
template <typename Set>
void automate (const RenderSpec& spec, int b, Set&& set)
{
    const int every = juce::jmax (1, 512 / spec.block);
    if (b % every != 0) return;
    const int k = b / every;
    const float t = (float) b / (float) renderBlocks (spec);
    set ("threshold", 0.35f + 0.3f * t + 0.02f * (float) (k % 3 - 1));
    set ("strength", 1.0f - 0.6f * t);
    if (k % 7 == 0) set ("release", (float) (k / 7 % 9) / 8.0f);
    if (k == 70) set ("delta", 1.0f);
    if (k == 110) set ("delta", 0.0f);
    if (k == 150) set ("bypass", 1.0f);
    if (k == 190) set ("bypass", 0.0f);
}

constexpr juce::uint32 kHashStart = 2166136261u;
inline juce::uint32 hashOf (const void* data, size_t size, juce::uint32 h = kHashStart)   // FNV-1a
{
    for (auto* p = static_cast<const juce::uint8*> (data); size > 0; --size) h = (h ^ *p++) * 16777619u;
    return h;
}

struct Rendered
{
    juce::uint32 input = kHashStart;    // of everything that went in
    std::vector<juce::uint32> hashes;   // of the raw floats that came out, blocksPerHash() blocks each
    std::vector<float> kept;            // per piece: kKeptSamples of the left channel, then the right
    float peak = 0.0f;
};

/** Plays the signal, block by block. */
template <typename Process, typename Set>
Rendered play (const RenderSpec& spec, Process&& process, Set&& set)
{
    auto signal = makeSignal (spec);
    Rendered out;
    for (int c = 0; c < spec.channels; ++c) out.input = hashOf (signal.getReadPointer (c), (size_t) signal.getNumSamples() * sizeof (float), out.input);

    juce::AudioBuffer<float> buf (spec.channels, spec.block);
    juce::uint32 h = kHashStart;
    const int blocks = renderBlocks (spec), per = blocksPerHash (spec);
    for (int b = 0; b < blocks; ++b)
    {
        if (spec.automation) automate (spec, b, set);
        for (int c = 0; c < spec.channels; ++c) buf.copyFrom (c, 0, signal, c, b * spec.block, spec.block);
        process (buf, b);
        for (int c = 0; c < spec.channels; ++c)
        {
            h = hashOf (buf.getReadPointer (c), (size_t) spec.block * sizeof (float), h);
            signal.copyFrom (c, b * spec.block, buf, c, 0, spec.block);
        }
        if ((b + 1) % per == 0 || b + 1 == blocks) { out.hashes.push_back (h); h = kHashStart; }
    }
    for (double t : kKeptTimes)
        for (int c = 0; c < spec.channels; ++c)
        {
            const auto* p = signal.getReadPointer (c, (int) (t * spec.rate));
            out.kept.insert (out.kept.end(), p, p + kKeptSamples);
        }
    out.peak = signal.getMagnitude (0, signal.getNumSamples());
    return out;
}

/** Texts a user might type into a value box, besides the ones the plug-in shows. */
inline const std::vector<const char*>& typedTexts()
{
    static const std::vector<const char*> t { "", "0", "1", "46", "-46", "-46.27 dB", "+3", "12,5", "50%", "33.3 %", "250", "1000", "-200", "0.2 s", "1.5s", "20 ms", "1k",
                                              "on", "off", "On", "Off", "true", "-inf", "abc", "  -30  " };
    return t;
}

} // namespace compat
