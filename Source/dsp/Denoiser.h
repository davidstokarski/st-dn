#pragma once
#include "../Params.h"

namespace stdn::dsp
{

struct Settings
{
    float thresholdDb = limits::thresholdDefault;
    float strength = limits::strengthDefault * 0.01f;   // 0..1
    float releaseMs = limits::releaseDefault;
    bool delta = false;
    bool bypass = false;
};

/** ST DN's whole signal path, independent of AudioProcessor (offline testable). Zero latency.

    Each channel runs through six stages in series: a full-band expander, then five first-order high shelves
    (250 Hz .. 6 kHz). Every stage has its own detector, which hears only what that stage would turn down (the DI
    high-passed at the shelf's corner), so a ringing note keeps the stages its harmonics still need open while the
    buzz and hiss above them are turned down. A stage at 0 dB passes samples through untouched, bit for bit.

    Detector: peak over the last 20-25 ms (longer than one period of a low F#, 46 Hz, and of 100 / 120 Hz mains buzz,
    so the gain never follows single cycles), opening within a fraction of a millisecond. A sharp rise through the
    threshold (a pick attack) opens every stage at once for 20 ms, before their own detectors have made up their minds.

    Stage thresholds: the user's threshold is a full-band level. Noise is not equally loud in every band (hum is all
    lows, hiss all highs), so each stage's threshold sits below it by as much as the noise is weaker there. That shape
    (the noise profile) is learned from whatever stays below the threshold, and saved with the session.

    Threading: prepare() on the message thread; process() on the audio thread, allocation- and lock-free.
    The atomics at the bottom may be read from any thread. */
class Denoiser
{
public:
    static constexpr int numStages = 6;
    static constexpr int maxChannels = 2;
    static constexpr float kneeDb = 6.0f;                 // full reduction this far below a stage's threshold
    static constexpr std::array<float, numStages> cornerHz { 0.0f, 250.0f, 600.0f, 1400.0f, 3000.0f, 6000.0f };
    static constexpr std::array<float, numStages> rangeDb { 36.0f, 16.0f, 16.0f, 16.0f, 16.0f, 16.0f };   // at 100 %

    void prepare (double sampleRate, int numChannels);
    /** Clears filters and gains. The learned noise profile stays. */
    void reset() noexcept;

    void setSettings (const Settings&) noexcept;
    void process (float* const* io, int numChannels, int numSamples) noexcept;

    //==============================================================================
    /** Noise level per channel and stage (dB); empty string while nothing has been learned. Any thread. */
    juce::String getProfile() const;
    /** Restores a saved profile: picked up by the audio thread at its next block. Any thread. */
    void setProfile (const juce::String&);

    /** Full-band noise level learned so far (dB, the louder channel), or -120 when there is none yet. */
    float getNoiseFloorDb() const noexcept;
    /** Gain change of the stages right now at a frequency (dB, <= 0), for drawing. */
    float getResponseDb (float hz) const noexcept;

    /** in / out / reduction / detector levels for the display. */
    st::LevelHistory history;

private:
    static constexpr int numBuckets = 5;
    using Stages = std::array<float, numStages>;

    struct Channel
    {
        std::array<std::array<float, numBuckets>, numStages> buckets {}; // detector peaks, ~5 ms each
        Stages held {}, level {}, gain {}, target {};
        Stages noiseDb {}, thresholdDb {};
        std::array<float, numBuckets> recentDb {};                       // full-band level over the last 25 ms
        int attackBuckets = 0;                                           // > 0: a pick attack holds every stage open
        bool learned = false;
        int quietMs = 0;
    };

    double fs = 48000.0;
    int channels = 2;
    Settings settings;
    std::array<Channel, maxChannels> ch;
    using Double2 = st::dsp::Double2;   // left and right, worked on together
    struct HpCoeffs { double b0 = 1.0, b1 = 0.0, a1 = 0.0, a2 = 0.0; };                // high-pass has b2 == b0
    std::array<std::array<HpCoeffs, 2>, numStages> detCoeffs {};                       // 24 dB/oct high-passes (stages 1..)
    std::array<std::array<Double2, 2>, numStages> detZ1 {}, detZ2 {};
    double blockerG = 0.0;
    Double2 blockerState = st::dsp::pair (0.0);
    std::array<st::dsp::BlockPolePlan, numStages> lowPlan {};                          // shelves' one-pole high-pass plans
    std::array<Double2, numStages> lowState {};                                        // the shelves' one-pole low-passes
    float openCoeff = 1.0f, closeCoeff = 1.0f;
    float learnDown = 0.0f, learnUp = 0.0f;
    int bucketLength = 240, bucketCount = 0, bucketIndex = 0;
    int tickLength = 48, tickCount = 0;
    st::dsp::LinearSmoother bypassAmount, deltaAmount;

    // history frames (~4 ms)
    int frameLength = 192, frameCount = 0;
    float frameIn = 0.0f, frameOut = 0.0f, frameDet = 0.0f;
    double energyIn = 0.0, energyOut = 0.0;
    float energyCoeff = 0.0f;
    double eA = 1.0, eA48 = 1.0, eScale48 = 0.0;

    // shared with other threads
    std::array<std::array<std::atomic<float>, numStages>, maxChannels> sharedNoise {}, restoredNoise {};
    std::array<std::atomic<bool>, maxChannels> sharedLearned {}, restoredLearned {};
    std::atomic<bool> profileRestored { false };
    std::array<std::atomic<float>, numStages> sharedGain {};

    // One piece of a block (no bucket, tick or frame ends inside it)
    static constexpr int kPiece = 96;
    static constexpr int kLanes = 2 * numStages;       // a gain per stage and channel: stage 0 left, stage 0 right, stage 1 left, ...
    struct Piece
    {
        alignas (16) Double2 x[kPiece];                         // stereo input (double)
        alignas (16) float heard[numStages][2 * kPiece];        // what each detector hears (interleaved L, R per sample)
        alignas (16) float gain[kPiece][(size_t) kLanes];
        std::array<float, kLanes> loudest;                      // per detector
        bool moving = false;                                    // gain[] is filled; otherwise the gains stand still
        uint8_t stageSteadyMask = 0;                            // bit k: stage k gain is constant across this piece
        uint8_t stageOpenMask = 0;                              // bit k: stage k gain is identically 1.0 across this piece
    };
    void listen (Piece&, int numChannels, int numSamples) noexcept;
    void followGains (Piece&, int numChannels, int numSamples) noexcept;
    int followEvents (Piece&, int channel, int stage, int numSamples, float start, int attackAt, bool held) noexcept;
    bool allStagesOpen (int numChannels) const noexcept;
    void advanceOpenShelves (const Piece&, int numSamples) noexcept;
    template <bool moving> void turnDown (const Piece&, Double2* out, int numChannels, int numSamples) noexcept;
    void finishPiece (int numChannels, int numSamples) noexcept;

    void updateThresholds (Channel&) noexcept;
    void updateTarget (Channel&, int stage) noexcept;
    float targetFor (const Channel&, int stage, bool held) const noexcept;
    bool detectAttack (const Channel&) const noexcept;
    void learn (int channel) noexcept;
    void publish (int channel) noexcept;
};

} // namespace stdn::dsp
