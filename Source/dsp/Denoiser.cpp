#include "Denoiser.h"

namespace stdn::dsp
{

namespace
{
    constexpr float kSilenceDb = -100.0f;      // quieter than this is an empty region, not noise to learn from
    constexpr float kMaxOffsetDb = 45.0f;      // a stage's threshold never sits further below the user's
    constexpr int kLearnAfterMs = 120;         // below the threshold for this long = noise, not a gap between notes
    constexpr float kAttackRiseDb = 9.0f;      // this much louder than any moment of the last 25 ms = a pick attack
    constexpr int kAttackBuckets = 4;          // x 5 ms
    // Used until something has been learned: typical single-coil buzz, erring towards removing less.
    constexpr std::array<float, Denoiser::numStages> kDefaultOffsetDb { 0.0f, 4.0f, 7.0f, 10.0f, 14.0f, 18.0f };
}

void Denoiser::prepare (double sampleRate, int numChannels)
{
    fs = sampleRate > 0.0 ? sampleRate : 48000.0;
    channels = juce::jlimit (1, maxChannels, numChannels);

    // The full-band detector only drops DC, first order: a steeper filter would ring on after a muted note (and hold the
    // noise open) and shift the phase of hum, so its peak would no longer be the one the display shows.
    dcBlocker.prepare (fs, channels, 25.0);
    for (size_t k = 1; k < numStages; ++k)
    {
        // each detector hears what its shelf turns down
        const double hz = juce::jmin ((double) cornerHz[k], 0.4 * fs);
        const double q[2] = { 0.541196, 1.306563 };   // 4th-order Butterworth
        for (size_t s = 0; s < 2; ++s)
        {
            detectors[k][s].prepare (channels);
            detectors[k][s].setParameters (st::dsp::BiquadType::highPass, fs, hz, q[s]);
        }
        const double g = std::tan (st::dsp::kPi * hz / fs);
        lowG[k] = g / (1.0 + g);
    }

    openCoeff = st::dsp::onePoleCoeff (0.1, fs);
    closeCoeff = st::dsp::onePoleCoeff (settings.releaseMs, fs);
    learnDown = st::dsp::onePoleCoeff (150.0, 1000.0);
    learnUp = st::dsp::onePoleCoeff (2500.0, 1000.0);
    energyCoeff = st::dsp::onePoleCoeff (15.0, fs);
    bucketLength = juce::jmax (1, juce::roundToInt (fs * 0.005));
    tickLength = juce::jmax (1, juce::roundToInt (fs * 0.001));
    frameLength = juce::jmax (1, juce::roundToInt (fs * 0.004));
    history.setFrameRate (fs / (double) frameLength);
    bypassAmount.prepare (fs, 10.0);
    deltaAmount.prepare (fs, 10.0);
    reset();
}

void Denoiser::reset() noexcept
{
    dcBlocker.reset();
    for (auto& stage : detectors) for (auto& f : stage) f.reset();
    bucketCount = bucketIndex = tickCount = frameCount = 0;
    frameIn = frameOut = frameDet = 0.0f;
    energyIn = energyOut = 0.0;
    for (auto& c : ch)
    {
        c.lowState.fill (0.0);
        for (auto& b : c.buckets) b.fill (0.0f);
        c.held.fill (0.0f);
        c.level.fill (0.0f);
        c.recentDb.fill (st::dsp::kMinusInfDb);
        c.quietMs = 0;
        c.attackBuckets = 0;
        updateThresholds (c);
        c.gain = c.target;      // start closed: no burst of noise when playback starts
    }
    bypassAmount.setCurrentAndTarget (settings.bypass ? 1.0f : 0.0f);
    deltaAmount.setCurrentAndTarget (settings.delta ? 1.0f : 0.0f);
}

void Denoiser::setSettings (const Settings& s) noexcept
{
    const bool gainsChanged = ! juce::exactlyEqual (s.thresholdDb, settings.thresholdDb) || ! juce::exactlyEqual (s.strength, settings.strength);
    if (! juce::exactlyEqual (s.releaseMs, settings.releaseMs)) closeCoeff = st::dsp::onePoleCoeff (s.releaseMs, fs);
    settings = s;
    bypassAmount.setTarget (s.bypass ? 1.0f : 0.0f);
    deltaAmount.setTarget (s.delta ? 1.0f : 0.0f);
    if (gainsChanged) for (auto& c : ch) updateThresholds (c);
}

//==============================================================================
void Denoiser::updateThresholds (Channel& c) noexcept
{
    for (size_t k = 0; k < numStages; ++k)
    {
        const float offset = c.learned ? juce::jlimit (0.0f, kMaxOffsetDb, c.noiseDb[0] - c.noiseDb[k]) : kDefaultOffsetDb[k];
        c.thresholdDb[k] = settings.thresholdDb - offset;
        updateTarget (c, (int) k);
    }
}

void Denoiser::updateTarget (Channel& c, int stage) noexcept
{
    const auto k = (size_t) stage;
    if (c.attackBuckets > 0) { c.target[k] = 1.0f; return; }
    const float below = juce::jlimit (0.0f, 1.0f, (c.thresholdDb[k] - st::dsp::fastGainToDb (c.level[k])) / kneeDb);
    const float amount = below * below * (3.0f - 2.0f * below) * settings.strength;
    c.target[k] = amount > 0.0f ? st::dsp::fastDbToGain (-rangeDb[k] * amount) : 1.0f;
}

void Denoiser::detectAttack (Channel& c) noexcept
{
    const float now = st::dsp::fastGainToDb (c.level[0]);
    if (now < settings.thresholdDb || now < *std::min_element (c.recentDb.begin(), c.recentDb.end()) + kAttackRiseDb) return;
    c.attackBuckets = kAttackBuckets;
    c.target.fill (1.0f);
    c.gain.fill (1.0f);   // at once: the signal is only as loud as the threshold here, so the step is inaudible
}

void Denoiser::learn (int channel) noexcept
{
    auto& c = ch[(size_t) channel];
    const float full = st::dsp::fastGainToDb (c.level[0]);
    if (full >= settings.thresholdDb || full < kSilenceDb) { c.quietMs = 0; return; }
    // a steep fall is the edge of an empty region (or a hand on the strings), not noise
    if (full < *std::max_element (c.recentDb.begin(), c.recentDb.end()) - 4.0f) { c.quietMs = juce::jmin (c.quietMs, kLearnAfterMs - 30); return; }
    if (++c.quietMs < kLearnAfterMs) return;

    // Follow the floor: down quickly, up slowly, so the tail of a note hardly moves it and the pause after it corrects it.
    for (size_t k = 0; k < numStages; ++k)
    {
        const float now = st::dsp::fastGainToDb (c.level[k]);
        auto& n = c.noiseDb[k];
        n = c.learned ? n + (now - n) * (now < n ? learnDown : learnUp) : now;
    }
    c.learned = true;
    updateThresholds (c);
    publish (channel);
}

void Denoiser::publish (int channel) noexcept
{
    const auto i = (size_t) channel;
    for (size_t k = 0; k < numStages; ++k) sharedNoise[i][k].store (ch[i].noiseDb[k], std::memory_order_relaxed);
    sharedLearned[i].store (ch[i].learned, std::memory_order_release);
}

//==============================================================================
void Denoiser::process (float* const* io, int numChannels, int numSamples) noexcept
{
    if (profileRestored.exchange (false, std::memory_order_acquire))
        for (size_t i = 0; i < maxChannels; ++i)
        {
            for (size_t k = 0; k < numStages; ++k) ch[i].noiseDb[k] = restoredNoise[i][k].load (std::memory_order_relaxed);
            ch[i].learned = restoredLearned[i].load (std::memory_order_relaxed);
            updateThresholds (ch[i]);
            publish ((int) i);
        }

    const int nc = juce::jmin (numChannels, channels);
    for (int i = 0; i < numSamples; ++i)
    {
        const float bypass = bypassAmount.getNext(), delta = deltaAmount.getNext();
        for (int n = 0; n < nc; ++n)
        {
            auto& c = ch[(size_t) n];
            float x = io[n][i];
            if (! std::isfinite (x)) x = 0.0f;   // never let a broken sample into the filters

            double y = x;
            for (size_t k = 0; k < numStages; ++k)
            {
                // detector: peak of this stage's range, current bucket + the held maximum of the earlier ones
                const float d = std::abs (k == 0 ? dcBlocker.processSample (n, x)
                                                 : detectors[k][1].processSample (n, detectors[k][0].processSample (n, x)));
                auto& bucket = c.buckets[k][(size_t) bucketIndex];
                if (d > bucket)
                {
                    bucket = d;
                    if (d > c.level[k])
                    {
                        c.level[k] = d;
                        updateTarget (c, (int) k);
                        if (k == 0) detectAttack (c);
                    }
                }

                float& g = c.gain[k];
                const float t = c.target[k];
                g += (t - g) * (t > g ? openCoeff : closeCoeff);
                if (std::abs (t - g) < 1.0e-5f) g = t;   // lands exactly, so an open stage is exactly transparent

                if (k == 0) { y *= (double) g; continue; }
                double& s = c.lowState[k];
                const double v = (y - s) * lowG[k];
                const double low = v + s;
                s = low + v;
                y += ((double) g - 1.0) * (y - low);
            }

            const auto wet = (float) y;
            float out = wet;
            if (delta > 0.0f) out = wet + delta * ((x - wet) - wet);
            if (bypass >= 1.0f) out = x;
            else if (bypass > 0.0f) out += bypass * (x - out);
            io[n][i] = out;

            const float shown = bypass >= 1.0f ? x : wet;   // the display shows the denoised level, also while listening to Delta
            frameIn = juce::jmax (frameIn, std::abs (x));
            frameOut = juce::jmax (frameOut, std::abs (shown));
            frameDet = juce::jmax (frameDet, c.level[0]);
            energyIn += energyCoeff * ((double) x * x - energyIn);
            energyOut += energyCoeff * ((double) shown * shown - energyOut);
        }

        if (++bucketCount >= bucketLength)
        {
            bucketCount = 0;
            bucketIndex = (bucketIndex + 1) % numBuckets;
            for (int n = 0; n < nc; ++n)
            {
                auto& c = ch[(size_t) n];
                c.recentDb[(size_t) bucketIndex] = st::dsp::fastGainToDb (c.level[0]);
                if (c.attackBuckets > 0 && --c.attackBuckets == 0) updateThresholds (c);
                for (size_t k = 0; k < numStages; ++k)
                {
                    c.buckets[k][(size_t) bucketIndex] = 0.0f;
                    const float held = *std::max_element (c.buckets[k].begin(), c.buckets[k].end());
                    if (! juce::exactlyEqual (held, c.level[k])) { c.level[k] = held; updateTarget (c, (int) k); }
                }
            }
        }

        if (++tickCount >= tickLength)
        {
            tickCount = 0;
            for (int n = 0; n < nc; ++n) learn (n);
        }

        if (++frameCount >= frameLength)
        {
            st::LevelHistory::Frame f;
            f.inDb = st::dsp::gainToDb (frameIn);
            f.outDb = st::dsp::gainToDb (frameOut);
            f.detDb = st::dsp::gainToDb (frameDet);
            f.grDb = energyIn > 1.0e-12 ? juce::jlimit (-96.0f, 0.0f, st::dsp::powerToDb ((float) (energyOut / energyIn))) : 0.0f;
            history.push (f);
            frameCount = 0;
            frameIn = frameOut = frameDet = 0.0f;
            for (size_t k = 0; k < numStages; ++k)
                sharedGain[k].store (nc > 1 ? juce::jmax (ch[0].gain[k], ch[1].gain[k]) : ch[0].gain[k], std::memory_order_relaxed);
        }
    }
    // the filters' tails (an idle track feeds exact zeros)
    for (auto& c : ch) for (auto& s : c.lowState) s = st::dsp::flushDenormal (s);
}

//==============================================================================
juce::String Denoiser::getProfile() const
{
    // a restored profile the audio thread hasn't picked up yet (no playback since the session opened) is still the profile
    const bool pending = profileRestored.load (std::memory_order_acquire);
    const auto& noise = pending ? restoredNoise : sharedNoise;
    const auto& learned = pending ? restoredLearned : sharedLearned;
    juce::StringArray rows;
    bool any = false;
    for (size_t i = 0; i < maxChannels; ++i)
    {
        juce::StringArray row;
        if (learned[i].load (std::memory_order_acquire))
        {
            any = true;
            for (const auto& n : noise[i]) row.add (juce::String (n.load (std::memory_order_relaxed), 1));
        }
        rows.add (row.joinIntoString (" "));
    }
    return any ? rows.joinIntoString ("|") : juce::String();
}

void Denoiser::setProfile (const juce::String& text)
{
    const auto rows = juce::StringArray::fromTokens (text, "|", {});
    for (size_t i = 0; i < maxChannels; ++i)
    {
        const auto values = juce::StringArray::fromTokens (rows[(int) i], " ", {});
        const bool valid = values.size() == numStages;
        for (size_t k = 0; k < numStages; ++k)
            restoredNoise[i][k].store (valid ? juce::jlimit (-120.0f, 0.0f, values[(int) k].getFloatValue()) : st::dsp::kMinusInfDb, std::memory_order_relaxed);
        restoredLearned[i].store (valid, std::memory_order_relaxed);
    }
    profileRestored.store (true, std::memory_order_release);
}

float Denoiser::getNoiseFloorDb() const noexcept
{
    float db = st::dsp::kMinusInfDb;
    for (size_t i = 0; i < maxChannels; ++i)
        if (sharedLearned[i].load (std::memory_order_acquire)) db = juce::jmax (db, sharedNoise[i][0].load (std::memory_order_relaxed));
    return db;
}

float Denoiser::getResponseDb (float hz) const noexcept
{
    float db = st::dsp::gainToDb (sharedGain[0].load (std::memory_order_relaxed));
    for (size_t k = 1; k < numStages; ++k)
    {
        // first-order high shelf: |1 + (g - 1) HP|
        const float g = sharedGain[k].load (std::memory_order_relaxed), r = hz / cornerHz[k];
        db += st::dsp::powerToDb ((1.0f + g * g * r * r) / (1.0f + r * r));
    }
    return db;
}

} // namespace stdn::dsp
