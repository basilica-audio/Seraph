#include "TestHelpers.h"
#include "dsp/DeEsser.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

// Relative de-esser: the same sibilant clip must be reduced by the same amount
// at any level, and the 4-12 kHz reduction must be what the meter says.
namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 32;
    constexpr int fftOrder = 16;

    struct Result
    {
        double meteredDb;
        double bandReductionDb;
    };

    // White noise high-passed at 6 kHz (two cascaded biquads), scaled to
    // `peakDb`: a stand-in for a sustained ess.
    Result runSibilant (float peakDb)
    {
        constexpr int warmup = 24000;
        constexpr int total = warmup + (1 << fftOrder);

        TestHelpers::DeterministicNoise noise;
        juce::dsp::IIR::Filter<float> first, second;
        first.coefficients = juce::dsp::IIR::Coefficients<float>::makeHighPass (sampleRate, 6000.0f);
        second.coefficients = first.coefficients;

        std::vector<float> input (total);
        float peak = 0.0f;

        for (auto& value : input)
        {
            value = second.processSample (first.processSample (noise.nextPink()));
            peak = std::max (peak, std::abs (value));
        }

        for (auto& value : input)
            value *= juce::Decibels::decibelsToGain (peakDb) / peak;

        DeEsser deEsser;
        deEsser.setAmountProportion (0.5f);
        deEsser.setFrequencyHz (6500.0f);
        deEsser.setRelativeEnabled (true);
        deEsser.prepare ({ sampleRate, static_cast<juce::uint32> (blockSize), 1 });

        auto output = input;
        double meteredSum = 0.0;
        int meteredCount = 0;

        for (int start = 0; start < total; start += blockSize)
        {
            float* channels[] = { output.data() + start };
            juce::dsp::AudioBlock<float> block (channels, 1,
                                                static_cast<size_t> (std::min (blockSize, total - start)));
            deEsser.process (block);

            if (start >= warmup)
            {
                meteredSum += deEsser.getCurrentGainReductionDb();
                ++meteredCount;
            }
        }

        auto bandEnergy = [] (const float* data)
        {
            const auto magnitudes = TestHelpers::magnitudeSpectrum (data, 1 << fftOrder, fftOrder);
            const auto binHz = sampleRate / static_cast<double> (1 << fftOrder);
            double energy = 0.0;

            for (size_t bin = 0; bin < magnitudes.size(); ++bin)
                if (const auto hz = static_cast<double> (bin) * binHz; hz >= 4000.0 && hz <= 12000.0)
                    energy += static_cast<double> (magnitudes[bin]) * static_cast<double> (magnitudes[bin]);

            return energy;
        };

        return { meteredSum / meteredCount,
                 10.0 * std::log10 (bandEnergy (input.data() + warmup) / bandEnergy (output.data() + warmup)) };
    }
}

TEST_CASE ("Relative de-esser reduces the same at -30, -18 and -6 dBFS", "[dsp][deess][relative]")
{
    const auto quiet = runSibilant (-30.0f);
    const auto medium = runSibilant (-18.0f);
    const auto hot = runSibilant (-6.0f);

    for (const auto& result : { quiet, medium, hot })
    {
        // WARN so the measured figures are in the log on success too.
        WARN ("metered " << result.meteredDb << " dB, 4-12 kHz " << result.bandReductionDb << " dB");
        CHECK (result.meteredDb > 3.0);
        CHECK (std::abs (result.bandReductionDb - result.meteredDb) < 1.0);
    }

    CHECK (std::abs (quiet.meteredDb - medium.meteredDb) < 1.0);
    CHECK (std::abs (hot.meteredDb - medium.meteredDb) < 1.0);
}

TEST_CASE ("Relative de-esser leaves a low tone alone", "[dsp][deess][relative]")
{
    DeEsser deEsser;
    deEsser.setAmountProportion (1.0f);
    deEsser.setFrequencyHz (6500.0f);
    deEsser.setRelativeEnabled (true);
    deEsser.prepare ({ sampleRate, 512, 1 });

    juce::AudioBuffer<float> buffer (1, 512);

    for (int sample = 0; sample < 512; ++sample)
        buffer.setSample (0, sample, 0.5f * static_cast<float> (
            std::sin (juce::MathConstants<double>::twoPi * 220.0 * sample / sampleRate)));

    juce::dsp::AudioBlock<float> block (buffer);
    deEsser.process (block);

    CHECK (juce::exactlyEqual (deEsser.getCurrentGainReductionDb(), 0.0f));
}
