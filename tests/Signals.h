#pragma once
#include <st_shell/st_shell.h>

/** Test material: a plucked guitar DI and the noise a pickup collects. Deterministic. */
namespace signals
{
using Buffer = juce::AudioBuffer<float>;
enum class Noise { hum, buzz, hiss, emi };

inline float db (float v) { return juce::Decibels::decibelsToGain (v); }

/** Karplus-Strong pluck with a pickup-like roll-off, added at `start`. */
inline void pluck (Buffer& b, double sr, double start, double length, double hz, float gain, juce::Random& rng, double decay = 0.9975, double mute = 0.0)
{
    std::vector<float> line ((size_t) juce::roundToInt (sr / hz - 0.5));   // the averaging adds half a sample
    float lp = 0.0f, last = 0.0f;
    for (auto& v : line) { lp += 0.55f * ((rng.nextFloat() * 2.0f - 1.0f) - lp); v = lp; }
    st::dsp::Biquad pickup;
    pickup.prepare (1);
    pickup.setParameters (st::dsp::BiquadType::lowPass, sr, 4200.0, 1.6);
    st::dsp::DcBlocker dc;   // a string's vibration has no DC; the loop does
    dc.prepare (sr, 1, 30.0);
    const int s0 = (int) (start * sr), n = juce::jmin ((int) (length * sr), b.getNumSamples() - s0);
    size_t w = 0;
    for (int i = 0; i < n; ++i)
    {
        const float v = line[w];
        line[w] = (float) decay * 0.5f * (v + last);
        last = v;
        w = (w + 1) % line.size();
        float y = pickup.processSample (0, dc.processSample (0, v)) * gain * (float) std::exp (-(i / sr) * mute);
        y *= (float) juce::jmin (1.0, i / (0.0005 * sr));        // the pick lets go
        y *= (float) juce::jmin (1.0, (n - i) / (0.004 * sr));   // the hand stops the string
        for (int c = 0; c < b.getNumChannels(); ++c) b.addSample (c, s0 + i, y);
    }
}

/** 8 s: silence (1 s), chugs, a ringing chord, a pause, a soft lead note that rings out. */
inline Buffer guitar (double sr, int channels = 1)
{
    Buffer b (channels, (int) (sr * 8.0));
    b.clear();
    juce::Random rng (11);
    for (int k = 0; k < 6; ++k) pluck (b, sr, 1.0 + 0.25 * k, 0.16, 73.4, 0.5f, rng, 0.996, 14.0);
    for (double hz : { 73.4, 110.0, 146.8 }) pluck (b, sr, 2.6, 2.0, hz, 0.22f, rng, 0.998, 0.6);
    pluck (b, sr, 5.4, 2.4, 392.0, 0.22f, rng, 0.9992, 0.8);
    b.applyGain (0.5f / b.getMagnitude (0, 0, b.getNumSamples()));
    return b;
}

/** Noise with a peak of `peakDb`. EMI = hum + buzz (120 Hz pulses) + hiss + a faint display whine. */
inline Buffer noise (Noise kind, double sr, double seconds, float peakDb, int channels = 1, double mains = 60.0)
{
    Buffer b (channels, (int) (sr * seconds));
    juce::Random rng (5);
    st::dsp::Biquad pickup;
    pickup.prepare (1);
    pickup.setParameters (st::dsp::BiquadType::lowPass, sr, 5000.0, 0.9);
    double lastPhase = 0.0, pulse = 0.0;
    for (int i = 0; i < b.getNumSamples(); ++i)
    {
        const double t = i / sr, w = juce::MathConstants<double>::twoPi * t;
        const double hum = std::sin (w * mains) + 0.25 * std::sin (w * 3.0 * mains + 0.4) + 0.1 * std::sin (w * 5.0 * mains);
        const double phase = std::fmod (t * 2.0 * mains, 1.0);
        pulse = phase < lastPhase ? (std::fmod (t * mains, 1.0) < 0.5 ? 1.0 : -1.0) : pulse * std::exp (-1.0 / (0.00025 * sr));
        lastPhase = phase;
        const double buzz = pickup.processSample (0, (float) pulse);
        const double hiss = rng.nextFloat() * 2.0 - 1.0;
        const double whine = std::sin (w * 3430.0);
        double v = 0.0;
        switch (kind)
        {
            case Noise::hum:  v = hum; break;
            case Noise::buzz: v = buzz + 0.02 * hiss; break;
            case Noise::hiss: v = hiss; break;
            case Noise::emi:  v = 0.5 * hum + buzz + 0.06 * hiss + 0.04 * whine; break;
        }
        for (int c = 0; c < channels; ++c) b.setSample (c, i, (float) v);
    }
    b.applyGain (db (peakDb) / b.getMagnitude (0, 0, b.getNumSamples()));
    return b;
}

inline Buffer mix (const Buffer& a, const Buffer& b)
{
    Buffer o (a);
    for (int c = 0; c < o.getNumChannels(); ++c) o.addFrom (c, 0, b, juce::jmin (c, b.getNumChannels() - 1), 0, juce::jmin (o.getNumSamples(), b.getNumSamples()));
    return o;
}

/** A high-gain amp, roughly: tight low cut, 50 dB of gain into two clipping stages, cabinet low-pass. */
inline Buffer amp (const Buffer& in, double sr)
{
    Buffer o (in);
    for (int c = 0; c < o.getNumChannels(); ++c)
    {
        st::dsp::Biquad tight, cab;
        tight.prepare (1); cab.prepare (1);
        tight.setParameters (st::dsp::BiquadType::highPass, sr, 110.0, 0.7);
        cab.setParameters (st::dsp::BiquadType::lowPass, sr, 4800.0, 0.8);
        auto* d = o.getWritePointer (c);
        for (int i = 0; i < o.getNumSamples(); ++i)
            d[i] = 0.5f * cab.processSample (0, std::tanh (2.0f * std::tanh (160.0f * tight.processSample (0, d[i]))));
    }
    return o;
}
} // namespace signals
