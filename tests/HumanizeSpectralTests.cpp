#include "TestHelpers.h"
#include "dsp/Doubler.h"

#include <catch2/catch_test_macros.hpp>

#include <vector>

// Humanize must drift a double's timing, not noise it up. A pure tone through
// the doubled voices at Humanize 100 % has to stay a tone: the wet signal's
// energy outside +-30 Hz of the carrier is bounded relative to the carrier.
// The old random-walk drift (one one-pole on white noise) put -4 dB (1 kHz) to
// +8 dB (3 kHz) of the carrier outside that band at only 25 %.
namespace
{
    constexpr double sampleRate = 48000.0;
    constexpr int blockSize = 256;
    constexpr int fftOrder = 18;                    // 262144 samples, 5.46 s
    constexpr int warmupBlocks = 200;               // > 1 s: smoothing and delay lines settled
    constexpr double guardBandHz = 30.0;

    // Wet-only energy (carrier band vs everything else) of a sine through the
    // doubler. The doubler adds its voices onto the input, so the wet signal is
    // the output minus the input.
    double outOfBandDb (Doubler::Mode mode, double toneHz)
    {
        Doubler doubler;
        doubler.setMode (mode);
        doubler.setAmountProportion (1.0f);
        doubler.setDetuneCents (0.0f);
        doubler.setWidthProportion (0.0f);
        doubler.setHumanizeProportion (1.0f);

        juce::dsp::ProcessSpec spec;
        spec.sampleRate = sampleRate;
        spec.maximumBlockSize = blockSize;
        spec.numChannels = 2;
        doubler.prepare (spec);

        const auto totalSamples = 1 << fftOrder;
        const auto captureBlocks = totalSamples / blockSize;

        std::vector<float> wet;
        wet.reserve (static_cast<size_t> (totalSamples));

        juce::AudioBuffer<float> buffer (2, blockSize);
        long long position = 0;

        for (int block = 0; block < warmupBlocks + captureBlocks; ++block)
        {
            std::vector<float> dry (static_cast<size_t> (blockSize));

            for (int sample = 0; sample < blockSize; ++sample, ++position)
            {
                dry[static_cast<size_t> (sample)] = 0.5f * static_cast<float> (
                    std::sin (juce::MathConstants<double>::twoPi * toneHz * static_cast<double> (position) / sampleRate));
                buffer.setSample (0, sample, dry[static_cast<size_t> (sample)]);
                buffer.setSample (1, sample, dry[static_cast<size_t> (sample)]);
            }

            juce::dsp::AudioBlock<float> audioBlock (buffer);
            doubler.process (audioBlock);

            if (block >= warmupBlocks)
                for (int sample = 0; sample < blockSize; ++sample)
                    wet.push_back (buffer.getSample (0, sample) - dry[static_cast<size_t> (sample)]);
        }

        const auto magnitudes = TestHelpers::magnitudeSpectrum (wet.data(), static_cast<int> (wet.size()), fftOrder);
        const auto binHz = sampleRate / static_cast<double> (1 << fftOrder);

        double carrierEnergy = 0.0;
        double otherEnergy = 0.0;

        for (size_t bin = 0; bin < magnitudes.size(); ++bin)
        {
            const auto energy = static_cast<double> (magnitudes[bin]) * static_cast<double> (magnitudes[bin]);

            if (std::abs (static_cast<double> (bin) * binHz - toneHz) <= guardBandHz)
                carrierEnergy += energy;
            else
                otherEnergy += energy;
        }

        REQUIRE (carrierEnergy > 0.0);
        return 10.0 * std::log10 (otherEnergy / carrierEnergy + 1.0e-30);
    }
}

TEST_CASE ("Humanize at 100% keeps a tone a tone (energy outside +-30 Hz below -60 dB)",
           "[dsp][doubler][humanize][spectral]")
{
    for (const auto mode : { Doubler::Mode::classic, Doubler::Mode::micro })
    {
        for (const auto toneHz : { 1000.0, 3000.0 })
        {
            const auto outsideDb = outOfBandDb (mode, toneHz);
            // WARN so the measured figure is in the log on success too.
            WARN ("mode " << static_cast<int> (mode) << ", tone " << toneHz << " Hz: " << outsideDb << " dB re carrier");
            CHECK (outsideDb < -60.0);
        }
    }
}
