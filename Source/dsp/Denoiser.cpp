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
    using st::dsp::pair;
    auto onePole = [this] (double hz) { const double g = std::tan (st::dsp::kPi * hz / fs); return g / (1.0 + g); };
    blockerG = pair (onePole (juce::jlimit (0.01, 0.49 * fs, 25.0)));
    for (size_t k = 1; k < numStages; ++k)
    {
        // each detector hears what its shelf turns down
        const double hz = juce::jmin ((double) cornerHz[k], 0.4 * fs);
        const double q[2] = { 0.541196, 1.306563 };   // 4th-order Butterworth
        for (size_t s = 0; s < 2; ++s)
        {
            const auto c = st::dsp::BiquadCoeffs::design (st::dsp::BiquadType::highPass, fs, hz, q[s]);
            auto& f = detectors[k][s];
            f.b0 = pair (c.b0); f.b1 = pair (c.b1); f.b2 = pair (c.b2); f.a1 = pair (c.a1); f.a2 = pair (c.a2);
        }
        lowG[k] = pair (onePole (hz));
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
    blockerState = st::dsp::pair (0.0);
    for (auto& stage : detectors) for (auto& f : stage) f.z1 = f.z2 = st::dsp::pair (0.0);
    lowState.fill (st::dsp::pair (0.0));
    bucketCount = bucketIndex = tickCount = frameCount = 0;
    frameIn = frameOut = frameDet = 0.0f;
    energyIn = energyOut = 0.0;
    for (auto& c : ch)
    {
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
    c.target[(size_t) stage] = targetFor (c, stage, c.attackBuckets > 0);
}

/** The gain a stage should have at its detector's level; `held`: a pick attack keeps it open. */
float Denoiser::targetFor (const Channel& c, int stage, bool held) const noexcept
{
    const auto k = (size_t) stage;
    if (held) return 1.0f;
    const float below = juce::jlimit (0.0f, 1.0f, (c.thresholdDb[k] - st::dsp::fastGainToDb (c.level[k])) / kneeDb);
    const float amount = below * below * (3.0f - 2.0f * below) * settings.strength;
    return amount > 0.0f ? st::dsp::fastDbToGain (-rangeDb[k] * amount) : 1.0f;
}

bool Denoiser::detectAttack (const Channel& c) const noexcept
{
    const float now = st::dsp::fastGainToDb (c.level[0]);
    return now >= settings.thresholdDb && now >= *std::min_element (c.recentDb.begin(), c.recentDb.end()) + kAttackRiseDb;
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
/** The detectors' filters, all in one loop (they don't depend on each other, so the processor overlaps them), and the
    loudest sample each of them heard. */
void Denoiser::listen (Piece& p, int n) noexcept
{
    using namespace st::dsp;
    auto f = detectors;
    auto s = blockerState;
    const auto g = blockerG;
    Double2 loudest[numStages];
    for (auto& l : loudest) l = pair (0.0);

    for (int i = 0; i < n; ++i)
    {
        const Double2 x = p.x[i];
        const Double2 v = (x - s) * g;
        const Double2 low = v + s;
        s = low + v;
        const Double2 d = magnitude (roundToFloat (x - low));
        p.heard[0][i] = d;
        loudest[0] = larger (loudest[0], d);

        for (size_t k = 1; k < numStages; ++k)
        {
            auto &a = f[k][0], &b = f[k][1];
            const Double2 y = a.b0 * x + a.z1;
            a.z1 = a.b1 * x - a.a1 * y + a.z2;
            a.z2 = a.b2 * x - a.a2 * y;
            const Double2 w = roundToFloat (y);
            const Double2 z = b.b0 * w + b.z1;
            b.z1 = b.b1 * w - b.a1 * z + b.z2;
            b.z2 = b.b2 * w - b.a2 * z;
            const Double2 h = magnitude (roundToFloat (z));
            p.heard[k][i] = h;
            loudest[k] = larger (loudest[k], h);
        }
    }

    for (size_t k = 1; k < numStages; ++k)
        for (size_t j = 0; j < 2; ++j) { detectors[k][j].z1 = f[k][j].z1; detectors[k][j].z2 = f[k][j].z2; }
    blockerState = s;
    for (size_t k = 0; k < numStages; ++k)
    {
        p.loudest[2 * k] = (float) first (loudest[k]);
        p.loudest[2 * k + 1] = (float) second (loudest[k]);
    }
}

/** One stage of one channel sample by sample: its detector rises to a new level, or a pick attack (at sample `attackAt`, if
    >= 0) opens it. Returns where an attack was found (stage 0 only), or attackAt. */
int Denoiser::followEvents (Piece& p, int channel, int stage, int n, float start, int attackAt, bool held) noexcept
{
    auto& c = ch[(size_t) channel];
    const auto k = (size_t) stage;
    const size_t lane = 2 * k + (size_t) channel;
    auto& bucket = c.buckets[k][(size_t) bucketIndex];
    float g = start, t = c.target[k];

    for (int i = 0; i < n; ++i)
    {
        // an attack opens the stage at once: the signal is only as loud as the threshold here, so the step is inaudible
        if (i == attackAt) { held = true; t = g = 1.0f; }
        const auto& heard = p.heard[k][i];
        const auto d = (float) (channel == 0 ? st::dsp::first (heard) : st::dsp::second (heard));
        if (d > bucket)
        {
            bucket = d;
            if (d > c.level[k])
            {
                c.level[k] = d;
                t = targetFor (c, stage, held);
                if (stage == 0 && detectAttack (c))
                {
                    if (attackAt < 0) attackAt = i;
                    held = true;
                    t = g = 1.0f;
                }
            }
        }
        g += (t - g) * (t > g ? openCoeff : closeCoeff);
        if (std::abs (t - g) < 1.0e-5f) g = t;   // lands exactly, so an open stage is exactly transparent
        p.gain[i][lane] = g;
    }
    c.target[k] = t;
    c.gain[k] = g;
    return attackAt;
}

/** Detector levels, targets and gains of every stage. */
void Denoiser::followGains (Piece& p, int nc, int n) noexcept
{
    using namespace st::dsp;
    alignas (16) std::array<float, kLanes> start, target, coeff, end;
    std::array<bool, kLanes> events {};
    p.moving = false;
    for (size_t k = 0; k < numStages; ++k)
        for (size_t c = 0; c < 2; ++c)
        {
            const size_t lane = 2 * k + c;
            const float g = ch[c].gain[k], t = ch[c].target[k];
            start[lane] = g;
            target[lane] = t;
            coeff[lane] = t > g ? openCoeff : closeCoeff;
            if ((int) c >= nc) { target[lane] = g; continue; }

            // peak of this stage's range: the current bucket + the held maximum of the earlier ones
            events[lane] = p.loudest[lane] > ch[c].level[k];
            auto& bucket = ch[c].buckets[k][(size_t) bucketIndex];
            if (! events[lane]) bucket = juce::jmax (bucket, p.loudest[lane]);
            if (events[lane] || ! juce::exactlyEqual (g, t)) p.moving = true;
        }
    if (! p.moving) return;

    // the targets stand still for most of them
    {
        Float4 g[kLanes / 4], t[kLanes / 4], a[kLanes / 4];
        for (int v = 0; v < kLanes / 4; ++v) { g[v] = load4 (start.data() + 4 * v); t[v] = load4 (target.data() + 4 * v); a[v] = load4 (coeff.data() + 4 * v); }
        for (int i = 0; i < n; ++i)
            for (int v = 0; v < kLanes / 4; ++v)
            {
                g[v] += (t[v] - g[v]) * a[v];
                store4 (p.gain[i] + 4 * v, g[v]);
            }
        for (int v = 0; v < kLanes / 4; ++v) store4 (end.data() + 4 * v, g[v]);
    }

    // the rest: something happens inside this piece
    for (int c = 0; c < nc; ++c)
    {
        auto& channel = ch[(size_t) c];
        const bool held = channel.attackBuckets > 0;
        int attackAt = -1;
        for (int k = 0; k < numStages; ++k)
        {
            const auto lane = (size_t) (2 * k + c);
            const bool lands = std::abs (target[lane] - end[lane]) < 1.0e-5f && ! juce::exactlyEqual (start[lane], target[lane]);
            if (events[lane] || lands || attackAt >= 0) attackAt = followEvents (p, c, k, n, start[lane], attackAt, held);
            else channel.gain[(size_t) k] = end[lane];
        }
        if (attackAt >= 0) channel.attackBuckets = kAttackBuckets;
    }
}

/** The audio: a gain, then five first-order high shelves in series. */
template <bool moving>
void Denoiser::turnDown (const Piece& p, Double2* out, int n) noexcept
{
    using namespace st::dsp;
    auto s = lowState;
    const auto lg = lowG;
    const Double2 one = pair (1.0);
    std::array<Double2, numStages> still;
    for (size_t k = 0; k < numStages; ++k)
        still[k] = pair ((double) ch[0].gain[k], (double) ch[1].gain[k]) - (k == 0 ? pair (0.0) : one);

    for (int i = 0; i < n; ++i)
    {
        auto change = [&] (size_t k)
        {
            if constexpr (! moving) return still[k];
            else if (k == 0) return pair ((double) p.gain[i][0], (double) p.gain[i][1]);
            else return pair ((double) p.gain[i][2 * k], (double) p.gain[i][2 * k + 1]) - one;
        };
        Double2 y = p.x[i];
        y *= change (0);
        for (size_t k = 1; k < numStages; ++k)
        {
            const Double2 v = (y - s[k]) * lg[k];
            const Double2 low = v + s[k];
            s[k] = low + v;
            y += change (k) * (y - low);
        }
        out[i] = y;
    }
    lowState = s;
}

/** What happens every bucket, millisecond and display frame. */
void Denoiser::finishPiece (int nc, int n) noexcept
{
    bucketCount += n;
    if (bucketCount >= bucketLength)
    {
        bucketCount = 0;
        bucketIndex = (bucketIndex + 1) % numBuckets;
        for (int i = 0; i < nc; ++i)
        {
            auto& c = ch[(size_t) i];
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

    tickCount += n;
    if (tickCount >= tickLength)
    {
        tickCount = 0;
        for (int i = 0; i < nc; ++i) learn (i);
    }

    frameCount += n;
    if (frameCount >= frameLength)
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

void Denoiser::process (float* const* io, int numChannels, int numSamples) noexcept
{
    using namespace st::dsp;
    if (profileRestored.exchange (false, std::memory_order_acquire))
        for (size_t i = 0; i < maxChannels; ++i)
        {
            for (size_t k = 0; k < numStages; ++k) ch[i].noiseDb[k] = restoredNoise[i][k].load (std::memory_order_relaxed);
            ch[i].learned = restoredLearned[i].load (std::memory_order_relaxed);
            updateThresholds (ch[i]);
            publish ((int) i);
        }

    const int nc = juce::jmin (numChannels, channels);
    Piece piece;
    Double2 result[kPiece];
    for (int start = 0; start < numSamples;)
    {
        // never across the end of a bucket, tick or display frame
        const int n = juce::jmin (juce::jmin (numSamples - start, (int) kPiece),
                                  juce::jmin (bucketLength - bucketCount, tickLength - tickCount, frameLength - frameCount));
        float in[2][kPiece] {};
        for (int c = 0; c < nc; ++c)
        {
            const float* x = io[c] + start;
            for (int i = 0; i < n; ++i) in[c][i] = std::abs (x[i]) <= std::numeric_limits<float>::max() ? x[i] : 0.0f;   // never let a broken sample into the filters
        }
        for (int i = 0; i < n; ++i) piece.x[i] = pair ((double) in[0][i], (double) in[1][i]);

        listen (piece, n);
        followGains (piece, nc, n);
        if (piece.moving) turnDown<true> (piece, result, n);
        else              turnDown<false> (piece, result, n);

        float wet[2][kPiece];
        for (int i = 0; i < n; ++i) { wet[0][i] = (float) first (result[i]); wet[1][i] = (float) second (result[i]); }

        const bool mixing = bypassAmount.isSmoothing() || deltaAmount.isSmoothing() || bypassAmount.getCurrent() > 0.0f || deltaAmount.getCurrent() > 0.0f;
        float shown[2][kPiece];
        const float* display[2] = { wet[0], wet[1] };   // the display shows the denoised level, also while listening to Delta
        if (! mixing)
            for (int c = 0; c < nc; ++c) std::copy (wet[c], wet[c] + n, io[c] + start);
        else
        {
            for (int i = 0; i < n; ++i)
            {
                const float bypass = bypassAmount.getNext(), delta = deltaAmount.getNext();
                for (int c = 0; c < nc; ++c)
                {
                    const float x = in[c][i], w = wet[c][i];
                    float out = w;
                    if (delta > 0.0f) out = w + delta * ((x - w) - w);
                    if (bypass >= 1.0f) out = x;
                    else if (bypass > 0.0f) out += bypass * (x - out);
                    io[c][start + i] = out;
                    shown[c][i] = bypass >= 1.0f ? x : w;
                }
            }
            display[0] = shown[0];
            display[1] = shown[1];
        }

        for (int c = 0; c < nc; ++c)
        {
            frameIn = juce::jmax (frameIn, peakOf (in[c], n));
            frameOut = juce::jmax (frameOut, peakOf (display[c], n));
            frameDet = juce::jmax (frameDet, ch[(size_t) c].level[0]);
        }
        // running energy before and after (display only); both channels' steps in one
        {
            Double2 energy = pair (energyIn, energyOut);
            const double k = energyCoeff, keep = 1.0 - k;
            const Double2 a = pair (nc > 1 ? keep * keep : keep), l = pair (nc > 1 ? k * keep : k), r = pair (nc > 1 ? k : 0.0);
            for (int i = 0; i < n; ++i)
            {
                const Double2 left = pair ((double) in[0][i], (double) display[0][i]), right = pair ((double) in[1][i], (double) (nc > 1 ? display[1][i] : 0.0f));
                energy = energy * a + (l * left * left + r * right * right);
            }
            energyIn = first (energy);
            energyOut = second (energy);
        }

        finishPiece (nc, n);
        start += n;
    }
    // the filters' tails (an idle track feeds exact zeros)
    for (auto& s : lowState) s = pair (flushDenormal (first (s)), flushDenormal (second (s)));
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
