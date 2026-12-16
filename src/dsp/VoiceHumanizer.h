#pragma once

#include <juce_core/juce_core.h>

#include <array>
#include <cmath>
#include <cstdint>

// Per-voice "humanisation": three independent, very slow band-limited random
// drifts of a doubled voice's timing, pitch and level, so a stack of voices
// comes apart the way real singers do instead of tracking clock-locked LFOs
// (SOTA DSP brief ss3.4).
//
// Each drift is uniform white noise from a seeded xorshift64 generator through
// THREE cascaded one-pole low-passes at 0.3 Hz, evaluated at a fixed
// *control* rate rather than per audio sample. A single one-pole is a random
// walk whose increments stay white, which as a delay offset is a noise
// generator (energy far outside the carrier of a tone through the voice); the
// cascade rolls off at 18 dB/octave, so the offset is smooth and the delay's
// read-head slope (the pitch error it causes) stays well below 0.2 %.
// The doubler additionally ramps the delay per audio sample between control
// updates (see Doubler::process()). The control rate is fixed at one update per
// controlIntervalSamples samples and driven by an internal counter, so the
// drift is independent of the host's block size and of how the engine happens
// to slice a block - two renders of the same material through the same
// prepare()/reset() sequence are bit-identical regardless of buffer size,
// which is what the determinism test in tests/DetuneTests.cpp pins.
//
// Seeds are compile-time constants derived from the voice index, so nothing
// here consults a clock or a random device: "random" means decorrelated, not
// unrepeatable.
//
// At depth == 0 every output is *exactly* 0.0f (not merely small), which is
// what keeps Classic mode bit-identical to v0.2.0 - see Doubler::process().
class VoiceHumanizer
{
public:
    // One control update per 32 samples, matching SeraphEngine's sub-block
    // slice length (brief ss3.7) - at 48 kHz that is a 1.5 kHz control rate,
    // three decades above the 0.5 Hz walk bandwidth.
    static constexpr int controlIntervalSamples = 32;

    void prepare (double newSampleRate, int voiceIndex) noexcept
    {
        sampleRate = newSampleRate > 0.0 ? newSampleRate : 44100.0;
        seedBase = 0x9E3779B97F4A7C15ull * static_cast<std::uint64_t> (voiceIndex + 1) + 0xD1B54A32D192ED03ull;

        const auto controlRate = sampleRate / static_cast<double> (controlIntervalSamples);
        smoothingCoefficient = static_cast<float> (
            1.0 - std::exp (-juce::MathConstants<double>::twoPi * walkFrequencyHz / controlRate));

        // The cascade's output variance is sigma_in^2 * sum(h[n]^2) for its
        // impulse response h. With a coefficient this small that sum is far
        // below one, so the raw output would be inaudible; scaling by its
        // inverse restores unit variance, and targetStandardDeviation then
        // places the clamp at ~2.8 sigma so it engages rarely. The sum is
        // evaluated numerically here (prepare() is never on the audio thread).
        std::array<double, cascadeStages> impulseState {};
        double sumSquares = 0.0;
        const auto smoothing = static_cast<double> (smoothingCoefficient);

        for (int n = 0; n < impulseResponseLength; ++n)
        {
            double value = n == 0 ? 1.0 : 0.0;

            for (auto& stage : impulseState)
            {
                stage += smoothing * (value - stage);
                value = stage;
            }

            sumSquares += value * value;
        }

        const auto whiteStandardDeviation = 1.0f / std::sqrt (3.0f); // uniform on [-1, 1]
        normalisationGain = targetStandardDeviation / whiteStandardDeviation
                            / static_cast<float> (std::sqrt (sumSquares));

        reset();
    }

    void reset() noexcept
    {
        for (size_t walk = 0; walk < static_cast<size_t> (numWalks); ++walk)
        {
            // Distinct, non-zero seed per walk per voice.
            states[walk] = seedBase ^ (0xA24BAED4963EE407ull * (walk + 1));
            if (states[walk] == 0)
                states[walk] = 0x853C49E6748FEA9Bull;

            filtered[walk].fill (0.0f);
        }

        sampleCounter = 0;
    }

    // Advances the walks by `numSamples` of audio time. Call once per slice
    // before reading the offsets below; the internal counter makes the result
    // independent of how the caller chunks its blocks.
    void advance (int numSamples) noexcept
    {
        sampleCounter += numSamples;

        while (sampleCounter >= controlIntervalSamples)
        {
            sampleCounter -= controlIntervalSamples;

            for (int walk = 0; walk < numWalks; ++walk)
            {
                auto value = nextWhite (states[static_cast<size_t> (walk)]);

                for (auto& stage : filtered[static_cast<size_t> (walk)])
                {
                    stage += smoothingCoefficient * (value - stage);
                    value = stage;
                }
            }
        }
    }

    // Timing drift in milliseconds, +/- maxTimingMs at depth 1.
    float getTimingOffsetMs (float depth01) const noexcept
    {
        return depth01 <= 0.0f ? 0.0f : depth01 * maxTimingMs * walkValue (0);
    }

    // Pitch drift in cents, +/- maxPitchCents at depth 1.
    float getPitchOffsetCents (float depth01) const noexcept
    {
        return depth01 <= 0.0f ? 0.0f : depth01 * maxPitchCents * walkValue (1);
    }

    // Level drift as a linear gain; exactly 1.0f at depth 0.
    float getLevelGain (float depth01) const noexcept
    {
        if (depth01 <= 0.0f)
            return 1.0f;

        return juce::Decibels::decibelsToGain (depth01 * maxLevelDb * walkValue (2));
    }

private:
    static constexpr int numWalks = 3;              // timing, pitch, level
    static constexpr int cascadeStages = 3;
    static constexpr int impulseResponseLength = 60000; // > 10 time constants at every supported rate
    static constexpr double walkFrequencyHz = 0.3;  // per stage
    // Timing is the quantity that moves the read head, so its range is set by
    // the pitch error it may cause: 1.5 ms at the 0.3 Hz cascade keeps the
    // peak slope under ~0.2 % (about 3 cents).
    static constexpr float maxTimingMs = 1.5f;
    static constexpr float maxPitchCents = 3.0f;
    static constexpr float maxLevelDb = 1.5f;
    static constexpr float targetStandardDeviation = 0.35f;

    float walkValue (int walk) const noexcept
    {
        return juce::jlimit (-1.0f, 1.0f, filtered[static_cast<size_t> (walk)][cascadeStages - 1] * normalisationGain);
    }

    // xorshift64*, mapped to a uniform value on [-1, 1]. Deliberately not
    // std::mt19937/std::uniform_real_distribution: those give no portability
    // guarantee on the exact bit sequence, and the determinism test needs one.
    static float nextWhite (std::uint64_t& state) noexcept
    {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        const auto scrambled = state * 0x2545F4914F6CDD1Dull;

        // Top 24 bits -> [0, 1), then centred. 24 bits is exactly float's
        // mantissa width, so no rounding is introduced by the conversion.
        const auto unitInterval = static_cast<float> (scrambled >> 40) * (1.0f / 16777216.0f);
        return unitInterval * 2.0f - 1.0f;
    }

    double sampleRate = 44100.0;
    std::uint64_t seedBase = 0;
    float smoothingCoefficient = 0.0f;
    float normalisationGain = 0.0f;

    std::array<std::uint64_t, numWalks> states {};
    std::array<std::array<float, cascadeStages>, numWalks> filtered {};
    int sampleCounter = 0;
};
