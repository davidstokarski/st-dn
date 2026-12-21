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
    blockerG = onePole (juce::jlimit (0.01, 0.49 * fs, 25.0));
    for (size_t k = 1; k < numStages; ++k)
    {
        // each detector hears what its shelf turns down
        const double hz = juce::jmin ((double) cornerHz[k], 0.4 * fs);
        const double q[2] = { 0.541196, 1.306563 };   // 4th-order Butterworth
        for (size_t s = 0; s < 2; ++s)
        {
            const auto c = st::dsp::BiquadCoeffs::design (st::dsp::BiquadType::highPass, fs, hz, q[s]);
            detCoeffs[k][s] = { c.b0, c.b1, c.a1, c.a2 };
        }
        const double gk = onePole (hz);
        lowPlan[k].set (1.0 - 2.0 * gk, 2.0 * gk, -(1.0 - gk), 1.0 - gk);
    }

    openCoeff = st::dsp::onePoleCoeff (0.1, fs);
    closeCoeff = st::dsp::onePoleCoeff (settings.releaseMs, fs);
    learnDown = st::dsp::onePoleCoeff (150.0, 1000.0);
    learnUp = st::dsp::onePoleCoeff (2500.0, 1000.0);
    energyCoeff = st::dsp::onePoleCoeff (15.0, fs);
    const double kE = (double) energyCoeff, keepE = 1.0 - kE;
    eA = channels > 1 ? keepE * keepE : keepE;
    tickLength = juce::jmax (1, juce::roundToInt (fs * 0.001));
    eA48 = std::pow (eA, (double) tickLength);
    eScale48 = (1.0 - eA48) / (double) (tickLength * channels);
    bucketLength = juce::jmax (1, juce::roundToInt (fs * 0.005));
    frameLength = juce::jmax (1, juce::roundToInt (fs * 0.004));
    history.setFrameRate (fs / (double) frameLength);
    bypassAmount.prepare (fs, 10.0);
    deltaAmount.prepare (fs, 10.0);
    reset();
}

void Denoiser::reset() noexcept
{
    blockerState = st::dsp::pair (0.0);
    for (auto& stage : detZ1) stage.fill (st::dsp::pair (0.0));
    for (auto& stage : detZ2) stage.fill (st::dsp::pair (0.0));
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
/** The detectors' filters in zero-spill parallel groups: Butterworth high-passes satisfy b1 = -2*b0 and b2 = b0,
    and on ARM64 NEON packing (a1, a2) and (b0_a, b0_b) with indexed-lane FMA keeps 3 stages (6 biquads) in <= 24
    vector registers with zero stack spills and 1-instruction interleaved float32x2_t peak+store. */
void Denoiser::listen (Piece& p, int nc, int n) noexcept
{
    using namespace st::dsp;

    if (nc == 1)
    {
        // Group A: stage 0 (blocker) + stages (1, 2) packed into Double2 lanes
        {
            double s0 = first (blockerState);
            const double g0 = blockerG;
            const Double2 b0_12a = pair (detCoeffs[1][0].b0, detCoeffs[2][0].b0);
            const Double2 a1_12a = pair (detCoeffs[1][0].a1, detCoeffs[2][0].a1);
            const Double2 a2_12a = pair (detCoeffs[1][0].a2, detCoeffs[2][0].a2);
            const Double2 b0_12b = pair (detCoeffs[1][1].b0, detCoeffs[2][1].b0);
            const Double2 a1_12b = pair (detCoeffs[1][1].a1, detCoeffs[2][1].a1);
            const Double2 a2_12b = pair (detCoeffs[1][1].a2, detCoeffs[2][1].a2);
            Double2 z1_12a = pair (first (detZ1[1][0]), first (detZ1[2][0]));
            Double2 z2_12a = pair (first (detZ2[1][0]), first (detZ2[2][0]));
            Double2 z1_12b = pair (first (detZ1[1][1]), first (detZ1[2][1]));
            Double2 z2_12b = pair (first (detZ2[1][1]), first (detZ2[2][1]));
            float pk0 = 0.0f;
            Double2 pk12 = pair (0.0);
            float* h0 = p.heard[0]; float* h1 = p.heard[1]; float* h2 = p.heard[2];

            for (int i = 0; i < n; ++i)
            {
                const double xs = first (p.x[i]);
                const Double2 xv = pair (xs);

                const double v0 = (xs - s0) * g0, lo0 = v0 + s0; s0 = lo0 + v0;
                const float d0 = std::abs ((float) (xs - lo0));
                h0[2 * i] = d0; pk0 = d0 > pk0 ? d0 : pk0;

                const Double2 bx12a = b0_12a * xv;
                const Double2 y12 = bx12a + z1_12a;
                z1_12a = (z2_12a - (bx12a + bx12a)) - a1_12a * y12;
                z2_12a = bx12a - a2_12a * y12;
                const Double2 w12 = roundToFloat (y12);
                const Double2 bx12b = b0_12b * w12;
                const Double2 z12 = bx12b + z1_12b;
                z1_12b = (z2_12b - (bx12b + bx12b)) - a1_12b * z12;
                z2_12b = bx12b - a2_12b * z12;
                const Double2 d12 = magnitude (roundToFloat (z12));
                h1[2 * i] = (float) first (d12); h2[2 * i] = (float) second (d12);
                pk12 = larger (pk12, d12);
            }
            blockerState = pair (s0, 0.0);
            detZ1[1][0] = pair (first (z1_12a), 0.0);  detZ2[1][0] = pair (first (z2_12a), 0.0);
            detZ1[1][1] = pair (first (z1_12b), 0.0);  detZ2[1][1] = pair (first (z2_12b), 0.0);
            detZ1[2][0] = pair (second (z1_12a), 0.0); detZ2[2][0] = pair (second (z2_12a), 0.0);
            detZ1[2][1] = pair (second (z1_12b), 0.0); detZ2[2][1] = pair (second (z2_12b), 0.0);
            p.loudest[0] = pk0; p.loudest[1] = 0.0f;
            p.loudest[2] = (float) first (pk12);  p.loudest[3] = 0.0f;
            p.loudest[4] = (float) second (pk12); p.loudest[5] = 0.0f;
        }
        // Group B: stages (3, 4) packed into Double2 lanes + stage 5 (scalar)
        {
            const Double2 b0_34a = pair (detCoeffs[3][0].b0, detCoeffs[4][0].b0);
            const Double2 a1_34a = pair (detCoeffs[3][0].a1, detCoeffs[4][0].a1);
            const Double2 a2_34a = pair (detCoeffs[3][0].a2, detCoeffs[4][0].a2);
            const Double2 b0_34b = pair (detCoeffs[3][1].b0, detCoeffs[4][1].b0);
            const Double2 a1_34b = pair (detCoeffs[3][1].a1, detCoeffs[4][1].a1);
            const Double2 a2_34b = pair (detCoeffs[3][1].a2, detCoeffs[4][1].a2);
            Double2 z1_34a = pair (first (detZ1[3][0]), first (detZ1[4][0]));
            Double2 z2_34a = pair (first (detZ2[3][0]), first (detZ2[4][0]));
            Double2 z1_34b = pair (first (detZ1[3][1]), first (detZ1[4][1]));
            Double2 z2_34b = pair (first (detZ2[3][1]), first (detZ2[4][1]));
            const double b0_5a = detCoeffs[5][0].b0, a1_5a = detCoeffs[5][0].a1, a2_5a = detCoeffs[5][0].a2;
            const double b0_5b = detCoeffs[5][1].b0, a1_5b = detCoeffs[5][1].a1, a2_5b = detCoeffs[5][1].a2;
            double z1_5a = first (detZ1[5][0]), z2_5a = first (detZ2[5][0]);
            double z1_5b = first (detZ1[5][1]), z2_5b = first (detZ2[5][1]);
            Double2 pk34 = pair (0.0);
            float pk5 = 0.0f;
            float* h3 = p.heard[3]; float* h4 = p.heard[4]; float* h5 = p.heard[5];

            for (int i = 0; i < n; ++i)
            {
                const double xs = first (p.x[i]);
                const Double2 xv = pair (xs);

                const Double2 bx34a = b0_34a * xv;
                const Double2 y34 = bx34a + z1_34a;
                z1_34a = (z2_34a - (bx34a + bx34a)) - a1_34a * y34;
                z2_34a = bx34a - a2_34a * y34;
                const Double2 w34 = roundToFloat (y34);
                const Double2 bx34b = b0_34b * w34;
                const Double2 z34 = bx34b + z1_34b;
                z1_34b = (z2_34b - (bx34b + bx34b)) - a1_34b * z34;
                z2_34b = bx34b - a2_34b * z34;
                const Double2 d34 = magnitude (roundToFloat (z34));
                h3[2 * i] = (float) first (d34); h4[2 * i] = (float) second (d34);
                pk34 = larger (pk34, d34);

                const double bx5a = b0_5a * xs;
                const double y5 = bx5a + z1_5a;
                z1_5a = (z2_5a - (bx5a + bx5a)) - a1_5a * y5;
                z2_5a = bx5a - a2_5a * y5;
                const double w5 = (double) (float) y5;
                const double bx5b = b0_5b * w5;
                const double z5 = bx5b + z1_5b;
                z1_5b = (z2_5b - (bx5b + bx5b)) - a1_5b * z5;
                z2_5b = bx5b - a2_5b * z5;
                const float d5 = std::abs ((float) z5);
                h5[2 * i] = d5; pk5 = d5 > pk5 ? d5 : pk5;
            }
            detZ1[3][0] = pair (first (z1_34a), 0.0);  detZ2[3][0] = pair (first (z2_34a), 0.0);
            detZ1[3][1] = pair (first (z1_34b), 0.0);  detZ2[3][1] = pair (first (z2_34b), 0.0);
            detZ1[4][0] = pair (second (z1_34a), 0.0); detZ2[4][0] = pair (second (z2_34a), 0.0);
            detZ1[4][1] = pair (second (z1_34b), 0.0); detZ2[4][1] = pair (second (z2_34b), 0.0);
            detZ1[5][0] = pair (z1_5a, 0.0); detZ2[5][0] = pair (z2_5a, 0.0);
            detZ1[5][1] = pair (z1_5b, 0.0); detZ2[5][1] = pair (z2_5b, 0.0);
            p.loudest[6]  = (float) first (pk34);  p.loudest[7]  = 0.0f;
            p.loudest[8]  = (float) second (pk34); p.loudest[9]  = 0.0f;
            p.loudest[10] = pk5; p.loudest[11] = 0.0f;
        }
        return;
    }

   #if defined (__aarch64__) || defined (_M_ARM64)
    // Stereo ARM64 NEON: pack {b0_a, b0_b} and {a1, a2} into single Double2 registers via indexed-lane FMA!
    // Group A (stage 0 + 1 + 2): 19 vector regs (0 spills!). Group B (stage 3 + 4 + 5): 24 vector regs (0 spills!).
    {
        const float64x2_t g0 = pair (blockerG);
        float64x2_t s0 = blockerState;
        const float64x2_t b0_1  = pair (detCoeffs[1][0].b0, detCoeffs[1][1].b0);
        const float64x2_t a_1a  = pair (detCoeffs[1][0].a1, detCoeffs[1][0].a2);
        const float64x2_t a_1b  = pair (detCoeffs[1][1].a1, detCoeffs[1][1].a2);
        const float64x2_t b0_2  = pair (detCoeffs[2][0].b0, detCoeffs[2][1].b0);
        const float64x2_t a_2a  = pair (detCoeffs[2][0].a1, detCoeffs[2][0].a2);
        const float64x2_t a_2b  = pair (detCoeffs[2][1].a1, detCoeffs[2][1].a2);
        float64x2_t z1_1a = detZ1[1][0], z2_1a = detZ2[1][0], z1_1b = detZ1[1][1], z2_1b = detZ2[1][1];
        float64x2_t z1_2a = detZ1[2][0], z2_2a = detZ2[2][0], z1_2b = detZ1[2][1], z2_2b = detZ2[2][1];
        float32x2_t pk0 = vdup_n_f32 (0.0f), pk1 = vdup_n_f32 (0.0f), pk2 = vdup_n_f32 (0.0f);
        float* h0 = p.heard[0]; float* h1 = p.heard[1]; float* h2 = p.heard[2];

        for (int i = 0; i < n; ++i)
        {
            const float64x2_t x = p.x[i];

            const float64x2_t v = vmulq_f64 (vsubq_f64 (x, s0), g0);
            const float64x2_t lo = vaddq_f64 (v, s0);
            s0 = vaddq_f64 (lo, v);
            const float32x2_t d0 = vabs_f32 (vcvt_f32_f64 (vsubq_f64 (x, lo)));
            vst1_f32 (h0 + 2 * i, d0);
            pk0 = vmax_f32 (pk0, d0);

            const float64x2_t bx1a = vmulq_laneq_f64 (x, b0_1, 0);
            const float64x2_t y1 = vaddq_f64 (bx1a, z1_1a);
            z1_1a = vfmsq_laneq_f64 (vsubq_f64 (z2_1a, vaddq_f64 (bx1a, bx1a)), y1, a_1a, 0);
            z2_1a = vfmsq_laneq_f64 (bx1a, y1, a_1a, 1);
            const float64x2_t w1 = vcvt_f64_f32 (vcvt_f32_f64 (y1));
            const float64x2_t bx1b = vmulq_laneq_f64 (w1, b0_1, 1);
            const float64x2_t z1 = vaddq_f64 (bx1b, z1_1b);
            z1_1b = vfmsq_laneq_f64 (vsubq_f64 (z2_1b, vaddq_f64 (bx1b, bx1b)), z1, a_1b, 0);
            z2_1b = vfmsq_laneq_f64 (bx1b, z1, a_1b, 1);
            const float32x2_t d1 = vabs_f32 (vcvt_f32_f64 (z1));
            vst1_f32 (h1 + 2 * i, d1);
            pk1 = vmax_f32 (pk1, d1);

            const float64x2_t bx2a = vmulq_laneq_f64 (x, b0_2, 0);
            const float64x2_t y2 = vaddq_f64 (bx2a, z1_2a);
            z1_2a = vfmsq_laneq_f64 (vsubq_f64 (z2_2a, vaddq_f64 (bx2a, bx2a)), y2, a_2a, 0);
            z2_2a = vfmsq_laneq_f64 (bx2a, y2, a_2a, 1);
            const float64x2_t w2 = vcvt_f64_f32 (vcvt_f32_f64 (y2));
            const float64x2_t bx2b = vmulq_laneq_f64 (w2, b0_2, 1);
            const float64x2_t z2 = vaddq_f64 (bx2b, z1_2b);
            z1_2b = vfmsq_laneq_f64 (vsubq_f64 (z2_2b, vaddq_f64 (bx2b, bx2b)), z2, a_2b, 0);
            z2_2b = vfmsq_laneq_f64 (bx2b, z2, a_2b, 1);
            const float32x2_t d2 = vabs_f32 (vcvt_f32_f64 (z2));
            vst1_f32 (h2 + 2 * i, d2);
            pk2 = vmax_f32 (pk2, d2);
        }
        blockerState = s0;
        detZ1[1][0] = z1_1a; detZ2[1][0] = z2_1a; detZ1[1][1] = z1_1b; detZ2[1][1] = z2_1b;
        detZ1[2][0] = z1_2a; detZ2[2][0] = z2_2a; detZ1[2][1] = z1_2b; detZ2[2][1] = z2_2b;
        vst1_f32 (&p.loudest[0], pk0);
        vst1_f32 (&p.loudest[2], pk1);
        vst1_f32 (&p.loudest[4], pk2);
    }
    {
        const float64x2_t b0_3 = pair (detCoeffs[3][0].b0, detCoeffs[3][1].b0);
        const float64x2_t a_3a = pair (detCoeffs[3][0].a1, detCoeffs[3][0].a2);
        const float64x2_t a_3b = pair (detCoeffs[3][1].a1, detCoeffs[3][1].a2);
        const float64x2_t b0_4 = pair (detCoeffs[4][0].b0, detCoeffs[4][1].b0);
        const float64x2_t a_4a = pair (detCoeffs[4][0].a1, detCoeffs[4][0].a2);
        const float64x2_t a_4b = pair (detCoeffs[4][1].a1, detCoeffs[4][1].a2);
        const float64x2_t b0_5 = pair (detCoeffs[5][0].b0, detCoeffs[5][1].b0);
        const float64x2_t a_5a = pair (detCoeffs[5][0].a1, detCoeffs[5][0].a2);
        const float64x2_t a_5b = pair (detCoeffs[5][1].a1, detCoeffs[5][1].a2);
        float64x2_t z1_3a = detZ1[3][0], z2_3a = detZ2[3][0], z1_3b = detZ1[3][1], z2_3b = detZ2[3][1];
        float64x2_t z1_4a = detZ1[4][0], z2_4a = detZ2[4][0], z1_4b = detZ1[4][1], z2_4b = detZ2[4][1];
        float64x2_t z1_5a = detZ1[5][0], z2_5a = detZ2[5][0], z1_5b = detZ1[5][1], z2_5b = detZ2[5][1];
        float32x2_t pk3 = vdup_n_f32 (0.0f), pk4 = vdup_n_f32 (0.0f), pk5 = vdup_n_f32 (0.0f);
        float* h3 = p.heard[3]; float* h4 = p.heard[4]; float* h5 = p.heard[5];

        for (int i = 0; i < n; ++i)
        {
            const float64x2_t x = p.x[i];

            const float64x2_t bx3a = vmulq_laneq_f64 (x, b0_3, 0);
            const float64x2_t y3 = vaddq_f64 (bx3a, z1_3a);
            z1_3a = vfmsq_laneq_f64 (vsubq_f64 (z2_3a, vaddq_f64 (bx3a, bx3a)), y3, a_3a, 0);
            z2_3a = vfmsq_laneq_f64 (bx3a, y3, a_3a, 1);
            const float64x2_t w3 = vcvt_f64_f32 (vcvt_f32_f64 (y3));
            const float64x2_t bx3b = vmulq_laneq_f64 (w3, b0_3, 1);
            const float64x2_t z3 = vaddq_f64 (bx3b, z1_3b);
            z1_3b = vfmsq_laneq_f64 (vsubq_f64 (z2_3b, vaddq_f64 (bx3b, bx3b)), z3, a_3b, 0);
            z2_3b = vfmsq_laneq_f64 (bx3b, z3, a_3b, 1);
            const float32x2_t d3 = vabs_f32 (vcvt_f32_f64 (z3));
            vst1_f32 (h3 + 2 * i, d3);
            pk3 = vmax_f32 (pk3, d3);

            const float64x2_t bx4a = vmulq_laneq_f64 (x, b0_4, 0);
            const float64x2_t y4 = vaddq_f64 (bx4a, z1_4a);
            z1_4a = vfmsq_laneq_f64 (vsubq_f64 (z2_4a, vaddq_f64 (bx4a, bx4a)), y4, a_4a, 0);
            z2_4a = vfmsq_laneq_f64 (bx4a, y4, a_4a, 1);
            const float64x2_t w4 = vcvt_f64_f32 (vcvt_f32_f64 (y4));
            const float64x2_t bx4b = vmulq_laneq_f64 (w4, b0_4, 1);
            const float64x2_t z4 = vaddq_f64 (bx4b, z1_4b);
            z1_4b = vfmsq_laneq_f64 (vsubq_f64 (z2_4b, vaddq_f64 (bx4b, bx4b)), z4, a_4b, 0);
            z2_4b = vfmsq_laneq_f64 (bx4b, z4, a_4b, 1);
            const float32x2_t d4 = vabs_f32 (vcvt_f32_f64 (z4));
            vst1_f32 (h4 + 2 * i, d4);
            pk4 = vmax_f32 (pk4, d4);

            const float64x2_t bx5a = vmulq_laneq_f64 (x, b0_5, 0);
            const float64x2_t y5 = vaddq_f64 (bx5a, z1_5a);
            z1_5a = vfmsq_laneq_f64 (vsubq_f64 (z2_5a, vaddq_f64 (bx5a, bx5a)), y5, a_5a, 0);
            z2_5a = vfmsq_laneq_f64 (bx5a, y5, a_5a, 1);
            const float64x2_t w5 = vcvt_f64_f32 (vcvt_f32_f64 (y5));
            const float64x2_t bx5b = vmulq_laneq_f64 (w5, b0_5, 1);
            const float64x2_t z5 = vaddq_f64 (bx5b, z1_5b);
            z1_5b = vfmsq_laneq_f64 (vsubq_f64 (z2_5b, vaddq_f64 (bx5b, bx5b)), z5, a_5b, 0);
            z2_5b = vfmsq_laneq_f64 (bx5b, z5, a_5b, 1);
            const float32x2_t d5 = vabs_f32 (vcvt_f32_f64 (z5));
            vst1_f32 (h5 + 2 * i, d5);
            pk5 = vmax_f32 (pk5, d5);
        }
        detZ1[3][0] = z1_3a; detZ2[3][0] = z2_3a; detZ1[3][1] = z1_3b; detZ2[3][1] = z2_3b;
        detZ1[4][0] = z1_4a; detZ2[4][0] = z2_4a; detZ1[4][1] = z1_4b; detZ2[4][1] = z2_4b;
        detZ1[5][0] = z1_5a; detZ2[5][0] = z2_5a; detZ1[5][1] = z1_5b; detZ2[5][1] = z2_5b;
        vst1_f32 (&p.loudest[6],  pk3);
        vst1_f32 (&p.loudest[8],  pk4);
        vst1_f32 (&p.loudest[10], pk5);
    }
   #else
    // Portable stereo (x86_64/SSE2): 2 stages per group to fit comfortably in 16 XMM registers
    {
        const Double2 g0 = pair (blockerG);
        Double2 s0 = blockerState, pk0 = pair (0.0);
        const Double2 b0_1a = pair (detCoeffs[1][0].b0), a1_1a = pair (detCoeffs[1][0].a1), a2_1a = pair (detCoeffs[1][0].a2);
        const Double2 b0_1b = pair (detCoeffs[1][1].b0), a1_1b = pair (detCoeffs[1][1].a1), a2_1b = pair (detCoeffs[1][1].a2);
        Double2 z1_1a = detZ1[1][0], z2_1a = detZ2[1][0], z1_1b = detZ1[1][1], z2_1b = detZ2[1][1], pk1 = pair (0.0);
        float* h0 = p.heard[0]; float* h1 = p.heard[1];
        for (int i = 0; i < n; ++i)
        {
            const Double2 x = p.x[i];
            const Double2 v = (x - s0) * g0, lo = v + s0; s0 = lo + v;
            const Double2 d0 = magnitude (roundToFloat (x - lo));
            h0[2 * i] = (float) first (d0); h0[2 * i + 1] = (float) second (d0);
            pk0 = larger (pk0, d0);

            const Double2 bx1a = b0_1a * x, y1 = bx1a + z1_1a;
            z1_1a = (z2_1a - (bx1a + bx1a)) - a1_1a * y1;
            z2_1a = bx1a - a2_1a * y1;
            const Double2 w1 = roundToFloat (y1), bx1b = b0_1b * w1, z1 = bx1b + z1_1b;
            z1_1b = (z2_1b - (bx1b + bx1b)) - a1_1b * z1;
            z2_1b = bx1b - a2_1b * z1;
            const Double2 d1 = magnitude (roundToFloat (z1));
            h1[2 * i] = (float) first (d1); h1[2 * i + 1] = (float) second (d1);
            pk1 = larger (pk1, d1);
        }
        blockerState = s0;
        detZ1[1][0] = z1_1a; detZ2[1][0] = z2_1a; detZ1[1][1] = z1_1b; detZ2[1][1] = z2_1b;
        p.loudest[0] = (float) first (pk0); p.loudest[1] = (float) second (pk0);
        p.loudest[2] = (float) first (pk1); p.loudest[3] = (float) second (pk1);
    }
    for (size_t k = 2; k < numStages; ++k)
    {
        const Double2 b0a = pair (detCoeffs[k][0].b0), a1a = pair (detCoeffs[k][0].a1), a2a = pair (detCoeffs[k][0].a2);
        const Double2 b0b = pair (detCoeffs[k][1].b0), a1b = pair (detCoeffs[k][1].a1), a2b = pair (detCoeffs[k][1].a2);
        Double2 z1a = detZ1[k][0], z2a = detZ2[k][0], z1b = detZ1[k][1], z2b = detZ2[k][1], pk = pair (0.0);
        float* hk = p.heard[k];
        for (int i = 0; i < n; ++i)
        {
            const Double2 x = p.x[i];
            const Double2 bxa = b0a * x, y = bxa + z1a;
            z1a = (z2a - (bxa + bxa)) - a1a * y;
            z2a = bxa - a2a * y;
            const Double2 w = roundToFloat (y), bxb = b0b * w, z = bxb + z1b;
            z1b = (z2b - (bxb + bxb)) - a1b * z;
            z2b = bxb - a2b * z;
            const Double2 d = magnitude (roundToFloat (z));
            hk[2 * i] = (float) first (d); hk[2 * i + 1] = (float) second (d);
            pk = larger (pk, d);
        }
        detZ1[k][0] = z1a; detZ2[k][0] = z2a; detZ1[k][1] = z1b; detZ2[k][1] = z2b;
        p.loudest[2 * k] = (float) first (pk); p.loudest[2 * k + 1] = (float) second (pk);
    }
   #endif
}

/** One stage of one channel sample by sample: its detector rises to a new level, or a pick attack (at sample `attackAt`, if
    >= 0) opens it. Returns where an attack was found (stage 0 only), or attackAt. */
int Denoiser::followEvents (Piece& p, int channel, int stage, int n, float start, int attackAt, bool held) noexcept
{
    auto& c = ch[(size_t) channel];
    const auto k = (size_t) stage;
    const size_t lane = 2 * k + (size_t) channel;
    auto& bucket = c.buckets[k][(size_t) bucketIndex];
    const float* heard = p.heard[k] + channel;
    const float attackFloorDb = stage == 0 ? juce::jmax (settings.thresholdDb, *std::min_element (c.recentDb.begin(), c.recentDb.end()) + kAttackRiseDb) : 0.0f;
    float g = start, t = c.target[k];

    for (int i = 0; i < n; ++i)
    {
        // an attack opens the stage at once: the signal is only as loud as the threshold here, so the step is inaudible
        if (i == attackAt) { held = true; t = g = 1.0f; }
        const float d = heard[2 * i];
        if (d > bucket)
        {
            bucket = d;
            if (d > c.level[k])
            {
                c.level[k] = d;
                t = targetFor (c, stage, held);
                if (stage == 0 && st::dsp::fastGainToDb (d) >= attackFloorDb)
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
    uint8_t steadyMask = 0, openMask = 0;
    for (size_t k = 0; k < numStages; ++k)
    {
        bool stSteady = true, stOpen = true;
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
            const bool laneMoving = events[lane] || ! juce::exactlyEqual (g, t);
            if (laneMoving) { p.moving = true; stSteady = false; stOpen = false; }
            else if (! juce::exactlyEqual (g, 1.0f)) stOpen = false;
        }
        if (stSteady) steadyMask |= (uint8_t) (1u << k);
        if (stOpen)   openMask   |= (uint8_t) (1u << k);
    }
    p.stageSteadyMask = steadyMask;
    p.stageOpenMask = openMask;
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
            if (events[lane] || lands || attackAt >= 0)
            {
                attackAt = followEvents (p, c, k, n, start[lane], attackAt, held);
                p.stageSteadyMask &= (uint8_t) ~(1u << k);
                p.stageOpenMask   &= (uint8_t) ~(1u << k);
            }
            else channel.gain[(size_t) k] = end[lane];
        }
        if (attackAt >= 0) channel.attackBuckets = kAttackBuckets;
    }
}

bool Denoiser::allStagesOpen (int nc) const noexcept
{
    for (size_t k = 0; k < numStages; ++k)
    {
        if (! juce::exactlyEqual (ch[0].gain[k], 1.0f)) return false;
        if (nc > 1 && ! juce::exactlyEqual (ch[1].gain[k], 1.0f)) return false;
    }
    return true;
}

void Denoiser::advanceOpenShelves (const Piece& p, int n) noexcept
{
    using namespace st::dsp;
    // All 5 shelves at 0 dB: output == p.x bit-for-bit; advance all 5 independent 1-pole states in ONE pass over p.x!
   #if defined (__aarch64__) || defined (_M_ARM64)
    const float64x2_t ab1 = pair (lowPlan[1].a, lowPlan[1].b);
    const float64x2_t ab2 = pair (lowPlan[2].a, lowPlan[2].b);
    const float64x2_t ab3 = pair (lowPlan[3].a, lowPlan[3].b);
    const float64x2_t ab4 = pair (lowPlan[4].a, lowPlan[4].b);
    const float64x2_t ab5 = pair (lowPlan[5].a, lowPlan[5].b);
    float64x2_t s1 = lowState[1], s2 = lowState[2], s3 = lowState[3], s4 = lowState[4], s5 = lowState[5];
    for (int i = 0; i < n; ++i)
    {
        const float64x2_t x = p.x[i];
        s1 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, ab1, 1), s1, ab1, 0);
        s2 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, ab2, 1), s2, ab2, 0);
        s3 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, ab3, 1), s3, ab3, 0);
        s4 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, ab4, 1), s4, ab4, 0);
        s5 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, ab5, 1), s5, ab5, 0);
    }
    lowState[1] = s1; lowState[2] = s2; lowState[3] = s3; lowState[4] = s4; lowState[5] = s5;
   #else
    const Double2 a1 = pair (lowPlan[1].a), b1 = pair (lowPlan[1].b);
    const Double2 a2 = pair (lowPlan[2].a), b2 = pair (lowPlan[2].b);
    const Double2 a3 = pair (lowPlan[3].a), b3 = pair (lowPlan[3].b);
    const Double2 a4 = pair (lowPlan[4].a), b4 = pair (lowPlan[4].b);
    const Double2 a5 = pair (lowPlan[5].a), b5 = pair (lowPlan[5].b);
    Double2 s1 = lowState[1], s2 = lowState[2], s3 = lowState[3], s4 = lowState[4], s5 = lowState[5];
    for (int i = 0; i < n; ++i)
    {
        const Double2 x = p.x[i];
        s1 = a1 * s1 + b1 * x;
        s2 = a2 * s2 + b2 * x;
        s3 = a3 * s3 + b3 * x;
        s4 = a4 * s4 + b4 * x;
        s5 = a5 * s5 + b5 * x;
    }
    lowState[1] = s1; lowState[2] = s2; lowState[3] = s3; lowState[4] = s4; lowState[5] = s5;
   #endif
}

/** The audio: a gain, then five first-order high shelves in series.
    Because each shelf's 1-pole high-pass response `hp = y - low` is time-invariant, BlockPolePlan runs 4-sample
    parallel BOTH when gains are steady AND when gains are moving! */
template <bool moving>
void Denoiser::turnDown (const Piece& p, Double2* out, int nc, int n) noexcept
{
    using namespace st::dsp;
    auto loadGain2 = [] (const float* ptr) noexcept -> Double2
    {
       #if defined (__aarch64__) || defined (_M_ARM64)
        return vcvt_f64_f32 (vld1_f32 (ptr));
       #else
        return pair ((double) ptr[0], (double) ptr[1]);
       #endif
    };

    const Double2 one = pair (1.0);
    // Fuse stage 0 directly into shelf 1 when stage 0 is open (eliminates memcpy(out, p.x) completely!)
    const bool s0Open = (p.stageOpenMask & 1u) != 0;
    const Double2* src1 = s0Open ? p.x : out;
    if (! s0Open)
    {
        if (! moving || (p.stageSteadyMask & 1u))
        {
            const Double2 vg0 = pair ((double) ch[0].gain[0], nc > 1 ? (double) ch[1].gain[0] : 0.0);
            for (int i = 0; i < n; ++i) out[i] = p.x[i] * vg0;
        }
        else
            for (int i = 0; i < n; ++i) out[i] = p.x[i] * loadGain2 (p.gain[i]);
    }
    bool outWritten = ! s0Open;

    for (size_t k = 1; k < numStages; ++k)
    {
        const Double2* inPtr = outWritten ? out : src1;
        const auto& pl = lowPlan[k];
        Double2 s = lowState[k];
        int i = 0;

        if (p.stageOpenMask & (1u << k))
        {
           #if defined (__aarch64__) || defined (_M_ARM64)
            const float64x2_t vA4B = pair (pl.a4, pl.b), vG01 = pair (pl.g0, pl.g1), vG2A = pair (pl.g2, pl.a);
            for (; i + 4 <= n; i += 4)
            {
                const float64x2_t u = vaddq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (inPtr[i], vG01, 0), inPtr[i + 1], vG01, 1),
                                                 vfmaq_laneq_f64 (vmulq_laneq_f64 (inPtr[i + 2], vG2A, 0), inPtr[i + 3], vA4B, 1));
                s = vfmaq_laneq_f64 (u, s, vA4B, 0);
            }
            for (; i < n; ++i) s = vfmaq_laneq_f64 (vmulq_laneq_f64 (inPtr[i], vA4B, 1), s, vG2A, 1);
           #else
            const Double2 vA4 = pair (pl.a4), vG0 = pair (pl.g0), vG1 = pair (pl.g1), vG2 = pair (pl.g2), vB = pair (pl.b), vA = pair (pl.a);
            for (; i + 4 <= n; i += 4)
                s = ((vG0 * inPtr[i] + vG1 * inPtr[i + 1]) + (vG2 * inPtr[i + 2] + vB * inPtr[i + 3])) + vA4 * s;
            for (; i < n; ++i)
                s = vA * s + vB * inPtr[i];
           #endif
        }
        else if (! moving || (p.stageSteadyMask & (1u << k)))
        {
            const Double2 chg = pair ((double) ch[0].gain[k] - 1.0, nc > 1 ? (double) ch[1].gain[k] - 1.0 : 0.0);
           #if defined (__aarch64__) || defined (_M_ARM64)
            const float64x2_t vA4B = pair (pl.a4, pl.b), vG01 = pair (pl.g0, pl.g1), vG2D = pair (pl.g2, pl.d);
            const float64x2_t vC01 = pair (pl.c, pl.c1), vC23 = pair (pl.c2, pl.c3), vH12 = pair (pl.h1, pl.h2), vH3A = pair (pl.h3, pl.a);
            for (; i + 4 <= n; i += 4)
            {
                const float64x2_t x0 = inPtr[i], x1 = inPtr[i + 1], x2 = inPtr[i + 2], x3 = inPtr[i + 3];
                const float64x2_t hp0 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vG2D, 1), s, vC01, 0);
                const float64x2_t hp1 = vfmaq_laneq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vH12, 0), x1, vG2D, 1), s, vC01, 1);
                const float64x2_t hp2 = vfmaq_laneq_f64 (vfmaq_laneq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vH12, 1), x1, vH12, 0), x2, vG2D, 1), s, vC23, 0);
                const float64x2_t hp3 = vfmaq_laneq_f64 (vaddq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vH3A, 0), x1, vH12, 1),
                                                                    vfmaq_laneq_f64 (vmulq_laneq_f64 (x2, vH12, 0), x3, vG2D, 1)), s, vC23, 1);
                const float64x2_t u = vaddq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vG01, 0), x1, vG01, 1),
                                                 vfmaq_laneq_f64 (vmulq_laneq_f64 (x2, vG2D, 0), x3, vA4B, 1));
                s = vfmaq_laneq_f64 (u, s, vA4B, 0);
                out[i]     = vfmaq_f64 (x0, chg, hp0);
                out[i + 1] = vfmaq_f64 (x1, chg, hp1);
                out[i + 2] = vfmaq_f64 (x2, chg, hp2);
                out[i + 3] = vfmaq_f64 (x3, chg, hp3);
            }
            for (; i < n; ++i)
            {
                const float64x2_t x = inPtr[i];
                const float64x2_t hp = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, vG2D, 1), s, vC01, 0);
                s = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, vA4B, 1), s, vH3A, 1);
                out[i] = vfmaq_f64 (x, chg, hp);
            }
           #else
            const Double2 vA4 = pair (pl.a4), vG0 = pair (pl.g0), vG1 = pair (pl.g1), vG2 = pair (pl.g2), vB = pair (pl.b), vA = pair (pl.a);
            const Double2 vC0 = pair (pl.c), vC1 = pair (pl.c1), vC2 = pair (pl.c2), vC3 = pair (pl.c3);
            const Double2 vD = pair (pl.d), vH1 = pair (pl.h1), vH2 = pair (pl.h2), vH3 = pair (pl.h3);
            for (; i + 4 <= n; i += 4)
            {
                const Double2 x0 = inPtr[i], x1 = inPtr[i + 1], x2 = inPtr[i + 2], x3 = inPtr[i + 3];
                const Double2 hp0 = vD * x0 + vC0 * s;
                const Double2 hp1 = (vH1 * x0 + vD * x1) + vC1 * s;
                const Double2 hp2 = ((vH2 * x0 + vH1 * x1) + vD * x2) + vC2 * s;
                const Double2 hp3 = ((vH3 * x0 + vH2 * x1) + (vH1 * x2 + vD * x3)) + vC3 * s;
                s = ((vG0 * x0 + vG1 * x1) + (vG2 * x2 + vB * x3)) + vA4 * s;
                out[i]     = x0 + chg * hp0;
                out[i + 1] = x1 + chg * hp1;
                out[i + 2] = x2 + chg * hp2;
                out[i + 3] = x3 + chg * hp3;
            }
            for (; i < n; ++i)
            {
                const Double2 x = inPtr[i];
                const Double2 hp = vC0 * s + vD * x;
                s = vA * s + vB * x;
                out[i] = x + chg * hp;
            }
           #endif
            outWritten = true;
        }
        else
        {
            const size_t off = 2 * k;
           #if defined (__aarch64__) || defined (_M_ARM64)
            const float64x2_t vA4B = pair (pl.a4, pl.b), vG01 = pair (pl.g0, pl.g1), vG2D = pair (pl.g2, pl.d);
            const float64x2_t vC01 = pair (pl.c, pl.c1), vC23 = pair (pl.c2, pl.c3), vH12 = pair (pl.h1, pl.h2), vH3A = pair (pl.h3, pl.a);
            for (; i + 4 <= n; i += 4)
            {
                const float64x2_t x0 = inPtr[i], x1 = inPtr[i + 1], x2 = inPtr[i + 2], x3 = inPtr[i + 3];
                const float64x2_t hp0 = vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vG2D, 1), s, vC01, 0);
                const float64x2_t hp1 = vfmaq_laneq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vH12, 0), x1, vG2D, 1), s, vC01, 1);
                const float64x2_t hp2 = vfmaq_laneq_f64 (vfmaq_laneq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vH12, 1), x1, vH12, 0), x2, vG2D, 1), s, vC23, 0);
                const float64x2_t hp3 = vfmaq_laneq_f64 (vaddq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vH3A, 0), x1, vH12, 1),
                                                                    vfmaq_laneq_f64 (vmulq_laneq_f64 (x2, vH12, 0), x3, vG2D, 1)), s, vC23, 1);
                const float64x2_t u = vaddq_f64 (vfmaq_laneq_f64 (vmulq_laneq_f64 (x0, vG01, 0), x1, vG01, 1),
                                                 vfmaq_laneq_f64 (vmulq_laneq_f64 (x2, vG2D, 0), x3, vA4B, 1));
                s = vfmaq_laneq_f64 (u, s, vA4B, 0);
                out[i]     = vfmaq_f64 (x0, vsubq_f64 (loadGain2 (p.gain[i]     + off), one), hp0);
                out[i + 1] = vfmaq_f64 (x1, vsubq_f64 (loadGain2 (p.gain[i + 1] + off), one), hp1);
                out[i + 2] = vfmaq_f64 (x2, vsubq_f64 (loadGain2 (p.gain[i + 2] + off), one), hp2);
                out[i + 3] = vfmaq_f64 (x3, vsubq_f64 (loadGain2 (p.gain[i + 3] + off), one), hp3);
            }
            for (; i < n; ++i)
            {
                const float64x2_t x = inPtr[i];
                const float64x2_t hp = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, vG2D, 1), s, vC01, 0);
                s = vfmaq_laneq_f64 (vmulq_laneq_f64 (x, vA4B, 1), s, vH3A, 1);
                out[i] = vfmaq_f64 (x, vsubq_f64 (loadGain2 (p.gain[i] + off), one), hp);
            }
           #else
            const Double2 vA4 = pair (pl.a4), vG0 = pair (pl.g0), vG1 = pair (pl.g1), vG2 = pair (pl.g2), vB = pair (pl.b), vA = pair (pl.a);
            const Double2 vC0 = pair (pl.c), vC1 = pair (pl.c1), vC2 = pair (pl.c2), vC3 = pair (pl.c3);
            const Double2 vD = pair (pl.d), vH1 = pair (pl.h1), vH2 = pair (pl.h2), vH3 = pair (pl.h3);
            for (; i + 4 <= n; i += 4)
            {
                const Double2 x0 = inPtr[i], x1 = inPtr[i + 1], x2 = inPtr[i + 2], x3 = inPtr[i + 3];
                const Double2 hp0 = vD * x0 + vC0 * s;
                const Double2 hp1 = (vH1 * x0 + vD * x1) + vC1 * s;
                const Double2 hp2 = ((vH2 * x0 + vH1 * x1) + vD * x2) + vC2 * s;
                const Double2 hp3 = ((vH3 * x0 + vH2 * x1) + (vH1 * x2 + vD * x3)) + vC3 * s;
                s = ((vG0 * x0 + vG1 * x1) + (vG2 * x2 + vB * x3)) + vA4 * s;
                out[i]     = x0 + (loadGain2 (p.gain[i]     + off) - one) * hp0;
                out[i + 1] = x1 + (loadGain2 (p.gain[i + 1] + off) - one) * hp1;
                out[i + 2] = x2 + (loadGain2 (p.gain[i + 2] + off) - one) * hp2;
                out[i + 3] = x3 + (loadGain2 (p.gain[i + 3] + off) - one) * hp3;
            }
            for (; i < n; ++i)
            {
                const Double2 x = inPtr[i];
                const Double2 hp = vC0 * s + vD * x;
                s = vA * s + vB * x;
                out[i] = x + (loadGain2 (p.gain[i] + off) - one) * hp;
            }
           #endif
            outWritten = true;
        }
        lowState[k] = s;
    }
    if (! outWritten)
        std::memcpy (out, p.x, (size_t) n * sizeof (Double2));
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
    if (nc <= 0 || numSamples <= 0) return;

    // Fast SIMD sanitization across the whole block once
    for (int c = 0; c < nc; ++c)
    {
        float* x = io[c];
        Float4 acc = four (0.0f);
        int i = 0;
        for (; i + 4 <= numSamples; i += 4) acc += load4 (x + i);
        float sum = lane (acc, 0) + lane (acc, 1) + lane (acc, 2) + lane (acc, 3);
        for (; i < numSamples; ++i) sum += x[i];
        if (! std::isfinite (sum))
            for (int k = 0; k < numSamples; ++k)
                if (! std::isfinite (x[k])) x[k] = 0.0f;
    }

    Piece piece;
    alignas (16) Double2 result[kPiece];
    for (int start = 0; start < numSamples;)
    {
        // never across the end of a bucket, tick or display frame
        const int n = juce::jmin (juce::jmin (numSamples - start, (int) kPiece),
                                  juce::jmin (bucketLength - bucketCount, tickLength - tickCount, frameLength - frameCount));
        const float* in0 = io[0] + start;
        const float* in1 = nc > 1 ? io[1] + start : nullptr;

        float pieceInPeak = 0.0f;
        float pieceInSq = 0.0f;
        if (nc > 1)
        {
            Float4 vMax = four (0.0f), vSq = four (0.0f);
            int i = 0;
            for (; i + 4 <= n; i += 4)
            {
                const Float4 vl = load4 (in0 + i), vr = load4 (in1 + i);
                vMax = larger (vMax, larger (magnitude (vl), magnitude (vr)));
                vSq += vl * vl + vr * vr;
                Double2 l01, l23, r01, r23;
                widen (vl, l01, l23);
                widen (vr, r01, r23);
                piece.x[i]     = zipLow  (l01, r01);
                piece.x[i + 1] = zipHigh (l01, r01);
                piece.x[i + 2] = zipLow  (l23, r23);
                piece.x[i + 3] = zipHigh (l23, r23);
            }
            pieceInPeak = largest (vMax);
            pieceInSq = sum (vSq);
            for (; i < n; ++i)
            {
                piece.x[i] = pair ((double) in0[i], (double) in1[i]);
                pieceInPeak = juce::jmax (pieceInPeak, juce::jmax (std::abs (in0[i]), std::abs (in1[i])));
                pieceInSq += in0[i] * in0[i] + in1[i] * in1[i];
            }
        }
        else
        {
            const Double2 z = pair (0.0);
            Float4 vMax = four (0.0f), vSq = four (0.0f);
            int i = 0;
            for (; i + 4 <= n; i += 4)
            {
                const Float4 vl = load4 (in0 + i);
                vMax = larger (vMax, magnitude (vl));
                vSq += vl * vl;
                Double2 l01, l23;
                widen (vl, l01, l23);
                piece.x[i]     = zipLow  (l01, z);
                piece.x[i + 1] = zipHigh (l01, z);
                piece.x[i + 2] = zipLow  (l23, z);
                piece.x[i + 3] = zipHigh (l23, z);
            }
            pieceInPeak = largest (vMax);
            pieceInSq = sum (vSq);
            for (; i < n; ++i)
            {
                piece.x[i] = pair ((double) in0[i], 0.0);
                pieceInPeak = juce::jmax (pieceInPeak, std::abs (in0[i]));
                pieceInSq += in0[i] * in0[i];
            }
        }

        listen (piece, nc, n);
        followGains (piece, nc, n);

        const bool mixing = bypassAmount.isSmoothing() || deltaAmount.isSmoothing() || bypassAmount.getCurrent() > 0.0f || deltaAmount.getCurrent() > 0.0f;
        const double decay = n == tickLength ? eA48 : std::pow (eA, (double) n);
        const double eScale = n == tickLength ? eScale48 : (1.0 - decay) / (double) (n * nc);

        // Fast path: all 6 stages completely open and no bypass/delta mix -> io is already bit-exact output!
        if (! piece.moving && ! mixing && piece.stageOpenMask == 0x3fu)
        {
            advanceOpenShelves (piece, n);
            frameIn = juce::jmax (frameIn, pieceInPeak);
            frameOut = juce::jmax (frameOut, pieceInPeak);
            const double addE = (double) pieceInSq * eScale;
            energyIn  = energyIn  * decay + addE;
            energyOut = energyOut * decay + addE;
            for (int c = 0; c < nc; ++c) frameDet = juce::jmax (frameDet, ch[(size_t) c].level[0]);
            finishPiece (nc, n);
            start += n;
            continue;
        }

        if (piece.moving) turnDown<true>  (piece, result, nc, n);
        else              turnDown<false> (piece, result, nc, n);

        // Track input peak before overwriting io[]
        frameIn = juce::jmax (frameIn, pieceInPeak);

        float pieceOutSq = 0.0f;
        if (! mixing)
        {
            float* out0 = io[0] + start;
            float* out1 = nc > 1 ? io[1] + start : nullptr;
            if (nc > 1)
            {
                Float4 vOutMax = four (0.0f), vOutSq = four (0.0f);
                int i = 0;
                for (; i + 4 <= n; i += 4)
                {
                    const Double2 r0 = result[i], r1 = result[i + 1], r2 = result[i + 2], r3 = result[i + 3];
                    const Float4 w0 = narrow (zipLow  (r0, r1), zipLow  (r2, r3));
                    const Float4 w1 = narrow (zipHigh (r0, r1), zipHigh (r2, r3));
                    vOutMax = larger (vOutMax, larger (magnitude (w0), magnitude (w1)));
                    vOutSq += w0 * w0 + w1 * w1;
                    store4 (out0 + i, w0);
                    store4 (out1 + i, w1);
                }
                float pk = largest (vOutMax);
                pieceOutSq = sum (vOutSq);
                for (; i < n; ++i)
                {
                    const float w0 = (float) first (result[i]), w1 = (float) second (result[i]);
                    out0[i] = w0; out1[i] = w1;
                    pk = juce::jmax (pk, juce::jmax (std::abs (w0), std::abs (w1)));
                    pieceOutSq += w0 * w0 + w1 * w1;
                }
                frameOut = juce::jmax (frameOut, pk);
            }
            else
            {
                Float4 vOutMax = four (0.0f), vOutSq = four (0.0f);
                int i = 0;
                for (; i + 4 <= n; i += 4)
                {
                    const Float4 w0 = narrow (zipLow (result[i], result[i + 1]), zipLow (result[i + 2], result[i + 3]));
                    vOutMax = larger (vOutMax, magnitude (w0));
                    vOutSq += w0 * w0;
                    store4 (out0 + i, w0);
                }
                float pk = largest (vOutMax);
                pieceOutSq = sum (vOutSq);
                for (; i < n; ++i)
                {
                    const float w0 = (float) first (result[i]);
                    out0[i] = w0;
                    pk = juce::jmax (pk, std::abs (w0));
                    pieceOutSq += w0 * w0;
                }
                frameOut = juce::jmax (frameOut, pk);
            }
        }
        else
        {
            float pk = 0.0f;
            for (int i = 0; i < n; ++i)
            {
                const float bypass = bypassAmount.getNext(), delta = deltaAmount.getNext();
                const float x0 = (float) first (piece.x[i]), w0 = (float) first (result[i]);
                float out0 = delta > 0.0f ? w0 + delta * ((x0 - w0) - w0) : w0;
                if (bypass >= 1.0f) out0 = x0;
                else if (bypass > 0.0f) out0 += bypass * (x0 - out0);
                io[0][start + i] = out0;
                const float sh0 = bypass >= 1.0f ? x0 : w0;
                pk = juce::jmax (pk, std::abs (sh0));
                pieceOutSq += sh0 * sh0;

                if (nc > 1)
                {
                    const float x1 = (float) second (piece.x[i]), w1 = (float) second (result[i]);
                    float out1 = delta > 0.0f ? w1 + delta * ((x1 - w1) - w1) : w1;
                    if (bypass >= 1.0f) out1 = x1;
                    else if (bypass > 0.0f) out1 += bypass * (x1 - out1);
                    io[1][start + i] = out1;
                    const float sh1 = bypass >= 1.0f ? x1 : w1;
                    pk = juce::jmax (pk, std::abs (sh1));
                    pieceOutSq += sh1 * sh1;
                }
            }
            frameOut = juce::jmax (frameOut, pk);
        }
        energyIn  = energyIn  * decay + (double) pieceInSq  * eScale;
        energyOut = energyOut * decay + (double) pieceOutSq * eScale;
        for (int c = 0; c < nc; ++c) frameDet = juce::jmax (frameDet, ch[(size_t) c].level[0]);

        finishPiece (nc, n);
        start += n;
    }
    // the filters' tails (an idle track feeds exact zeros)
    blockerState = pair (flushDenormal (first (blockerState)), flushDenormal (second (blockerState)));
    for (size_t k = 1; k < numStages; ++k)
        for (size_t s = 0; s < 2; ++s)
        {
            detZ1[k][s] = pair (flushDenormal (first (detZ1[k][s])), flushDenormal (second (detZ1[k][s])));
            detZ2[k][s] = pair (flushDenormal (first (detZ2[k][s])), flushDenormal (second (detZ2[k][s])));
        }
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
