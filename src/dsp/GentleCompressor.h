#pragma once

#include "NonFiniteGuard.h"
#include <juce_dsp/juce_dsp.h>

// A gentle, broadband, feed-forward downward compressor ("glue" style,
// hand-rolled rather than juce::dsp::Compressor) used to even out level
// before the doubler so all four doubled voices track a consistent main
// signal. Hand-rolled (mirroring DeEsser's structure) rather than wrapping
// juce::dsp::Compressor so CompAmount == 0% can be a bit-exact bypass -
// exactly the same reasoning DeEsser documents for its own hand-rolled
// detector, and needed to keep the plugin's null test bit-exact.
//
// A single Amount knob (0-100%) scales both threshold and ratio together
// from fully transparent (0%) to a gentle maximum (100%, -20 dBFS
// threshold, 3:1 ratio - "glue", not a squashing limiter). No automatic
// makeup gain is applied; use Seraph's Output trim to compensate perceived
// level changes, matching the plugin's minimal-knob philosophy.
//
// v0.2.0: program-dependent ("auto") release, directly sourced from the
// reference bus-compressor class's single most-cited defining feature (see
// docs/design-brief.md ss2.3). Two envelope followers share the same attack
// path but run distinct release time constants (a fast ~150 ms path and a
// slow ~1.0 s path); a smoothed (never switched) blend weight crossfades
// between them, biased toward the fast path immediately after a fresh
// transient and drifting toward the slow path the longer gain reduction has
// been continuously active - transparent on transients, glued on sustained
// program material, with no zipper/stepping at the blend boundary (see
// tests/EngineTests.cpp's release-blend continuity test). The exact time
// constants are reasoned, not sourced to the reference class's proprietary
// internal timing - see docs/design-brief.md ss5.
//
// v0.3.0: detection is per-channel independent by default (v0.2.0's
// documented behaviour), but can be stereo-linked via setLinkEnabled(). When
// linked, one shared envelope built from max(env_L, env_R) drives both
// channels - including the program-dependent auto-release state machine,
// which then runs once on the linked envelope rather than diverging per
// channel. Off is bit-identical to v0.2.0.
class GentleCompressor
{
public:
    GentleCompressor() = default;

    // Allocates per-channel envelope state. Must be called before the first
    // process() call, and again whenever sample rate/channel count/block
    // size change.
    void prepare (const juce::dsp::ProcessSpec& spec);

    // Clears envelope-follower state without deallocating.
    void reset();

    // Amount, 0-100%: scales threshold (0 dBFS down to thresholdMinDb) and
    // ratio (1:1 up to maxRatio) together. 0% is a bit-exact bypass.
    void setAmountProportion (float newAmount01);

    // Stereo-linked detection (v0.3.0). False is v0.2.0's behaviour.
    void setLinkEnabled (bool shouldLink) noexcept { linkEnabled = shouldLink; }

    // Processes `block` in place. A zero-sample block is a safe no-op. No
    // allocation occurs here.
    void process (juce::dsp::AudioBlock<float>& block) noexcept;

    // Current gain reduction in dB, averaged across channels - exposed for
    // metering/tests, not required for correct audio processing.
    float getCurrentGainReductionDb() const noexcept { return currentGainReductionDb; }

    // False once an envelope has overflowed or turned NaN (see DeEsser).
    bool hasFiniteState() const noexcept
    {
        for (size_t channel = 0; channel < envelopeFastState.size(); ++channel)
            if (! basilica::isFiniteSample (envelopeFastState[channel]) || ! basilica::isFiniteSample (envelopeSlowState[channel]))
                return false;

        return basilica::isFiniteSample (linkedEnvelopeFast) && basilica::isFiniteSample (linkedEnvelopeSlow);
    }

private:
    static constexpr float thresholdMinDb = -20.0f; // threshold at amount == 100%
    static constexpr float maxRatio = 3.0f;          // ratio at amount == 100%, deliberately gentle
    static constexpr double attackTimeSeconds = 0.015;

    // v0.2.0 program-dependent release: two release time constants blended
    // by releaseWeight below (see the class comment). releaseFastTimeSeconds
    // matches v1's old single fixed release exactly, so DeEss-off/Comp-off
    // behaviour at a fresh transient is unchanged in character.
    static constexpr double releaseFastTimeSeconds = 0.15;
    static constexpr double releaseSlowTimeSeconds = 1.0;

    // How quickly releaseWeight snaps back toward the fast path on a fresh
    // transient, and how slowly it drifts toward the slow path while gain
    // reduction is continuously active - both reasoned (see the class
    // comment/docs/design-brief.md ss5), not sourced to an exact figure.
    static constexpr double releaseWeightAttackTimeSeconds = 0.02;
    static constexpr double releaseWeightReleaseTimeSeconds = 0.5;

    static constexpr double smoothingTimeSeconds = 0.05;

    double sampleRate = 44100.0;

    // Per-channel envelope-follower state (one-pole attack/release on the
    // squared signal, mirroring DeEsser's detector), sized in prepare().
    // envelopeFast/envelopeSlow share the same attack path but run distinct
    // release coefficients; releaseWeight (0 = fully fast, 1 = fully slow)
    // is itself a smoothed one-pole value, never switched - see the class
    // comment for why this keeps the blend continuous/click-free.
    std::vector<float> envelopeFastState;
    std::vector<float> envelopeSlowState;
    std::vector<float> releaseWeightState;

    // The linked detector's own single set of state, kept separate from the
    // per-channel arrays so that toggling the link never has to reconcile
    // two differently-shaped histories.
    float linkedEnvelopeFast = 0.0f;
    float linkedEnvelopeSlow = 0.0f;
    float linkedReleaseWeight = 0.0f;
    bool linkEnabled = false;

    juce::SmoothedValue<float, juce::ValueSmoothingTypes::Linear> amountSmoothed;

    float lastAmount01 = 0.0f;
    float currentGainReductionDb = 0.0f;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (GentleCompressor)
};
