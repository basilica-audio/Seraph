#include "PluginProcessor.h"
#include "PluginEditor.h"
#include "params/ParameterIds.h"
#include "params/ParameterLayout.h"

#include <BinaryData.h>

#include <cmath>

namespace
{
    // The small, Seraph-specific config surface PresetManager needs (see
    // src/presets/PresetManager.h's class docs) - everything else about the
    // preset system is fully generic and portable across the suite (see
    // docs/preset-system-notes.md in sibling plugin nave, the M2 pilot).
    basilica::presets::PresetManagerConfig makePresetManagerConfig()
    {
        // JucePlugin_CFBundleIdentifier expands to a raw (unquoted) token
        // sequence, not a string literal - JUCE_STRINGIFY() is the
        // documented way to turn it into one. Always "com.yvesvogl.seraph"
        // here (BUNDLE_ID in CMakeLists.txt), matching the "plugin" field
        // baked into every presets/factory/*.json file.
        basilica::presets::PresetManagerConfig config;
        config.pluginId = JUCE_STRINGIFY (JucePlugin_CFBundleIdentifier);
        config.pluginName = JucePlugin_Name;
        config.manufacturerName = "Basilica Audio";
        // Presets saved before the suite adopted its trading name still live
        // under the old folder. PresetManager copies them across on first
        // construction - copies, never moves, so an older build still finds
        // its own. See docs/branding.md.
        config.legacyManufacturerName = "Yves Vogl";
        config.pluginVersion = JucePlugin_VersionString;
        // userPresetsDirectoryOverrideForTests intentionally left
        // default-constructed (empty) - production instances always use the
        // real platform-standard preset location (see PresetManager.h).
        return config;
    }

    // BinaryData symbol names are derived from the presets/factory/*.json
    // file names passed to juce_add_binary_data() in CMakeLists.txt (dots
    // become underscores) - this list must stay in sync with that SOURCES
    // list. Order here only affects factory-preset iteration order before
    // getAllPresets() re-sorts alphabetically, so it isn't otherwise
    // significant.
    std::vector<basilica::presets::FactoryPresetAsset> makeFactoryPresetAssets()
    {
        return {
            { BinaryData::default_json, BinaryData::default_jsonSize },
            { BinaryData::leadCutThrough_json, BinaryData::leadCutThrough_jsonSize },
            { BinaryData::leadIntimateCloseMic_json, BinaryData::leadIntimateCloseMic_jsonSize },
            { BinaryData::choirWideSpread_json, BinaryData::choirWideSpread_jsonSize },
            { BinaryData::choirTightBlend_json, BinaryData::choirTightBlend_jsonSize },
            { BinaryData::spokenGrowledInterlude_json, BinaryData::spokenGrowledInterlude_jsonSize },
            { BinaryData::glueOnly_json, BinaryData::glueOnly_jsonSize },
            { BinaryData::deEssOnlySurgical_json, BinaryData::deEssOnlySurgical_jsonSize },
            { BinaryData::wideDoubleNoDynamics_json, BinaryData::wideDoubleNoDynamics_jsonSize },
            { BinaryData::choirSacredShift_json, BinaryData::choirSacredShift_jsonSize },
            { BinaryData::doublerVintageMicro_json, BinaryData::doublerVintageMicro_jsonSize },
            { BinaryData::leadTightStackHumanized_json, BinaryData::leadTightStackHumanized_jsonSize },
        };
    }
}

//==============================================================================
SeraphAudioProcessor::SeraphAudioProcessor()
    : AudioProcessor (BusesProperties()
                          .withInput ("Input", juce::AudioChannelSet::stereo(), true)
                          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "PARAMETERS", createParameterLayout()),
      presetManager (apvts, makePresetManagerConfig(), makeFactoryPresetAssets())
{
    deEssAmount = apvts.getRawParameterValue (ParamIDs::deEss);
    deEssFreqHz = apvts.getRawParameterValue (ParamIDs::deEssFreq);
    deEssWidth = apvts.getRawParameterValue (ParamIDs::deEssWidth);
    deEssListen = apvts.getRawParameterValue (ParamIDs::deEssListen);
    airDb = apvts.getRawParameterValue (ParamIDs::air);
    compAmount = apvts.getRawParameterValue (ParamIDs::comp);
    doubleAmount = apvts.getRawParameterValue (ParamIDs::doubleAmount);
    doubleDetuneCents = apvts.getRawParameterValue (ParamIDs::doubleDetune);
    doubleWidth = apvts.getRawParameterValue (ParamIDs::doubleWidth);
    mixPercent = apvts.getRawParameterValue (ParamIDs::mix);
    outputDb = apvts.getRawParameterValue (ParamIDs::output);
    doubleMode = apvts.getRawParameterValue (ParamIDs::doubleMode);
    doubleHumanize = apvts.getRawParameterValue (ParamIDs::doubleHumanize);
    doubleFormant = apvts.getRawParameterValue (ParamIDs::doubleFormant);
    deEssLink = apvts.getRawParameterValue (ParamIDs::deEssLink);
    deEssKnee = apvts.getRawParameterValue (ParamIDs::deEssKnee);
    deEssMode = apvts.getRawParameterValue (ParamIDs::deEssMode);
    deEssLookahead = apvts.getRawParameterValue (ParamIDs::deEssLookahead);
    airFreq = apvts.getRawParameterValue (ParamIDs::airFreq);
    compLink = apvts.getRawParameterValue (ParamIDs::compLink);

    jassert (doubleMode != nullptr);
    jassert (doubleHumanize != nullptr);
    jassert (doubleFormant != nullptr);
    jassert (deEssLink != nullptr);
    jassert (deEssKnee != nullptr);
    jassert (deEssMode != nullptr);
    jassert (deEssLookahead != nullptr);
    jassert (airFreq != nullptr);
    jassert (compLink != nullptr);

    jassert (deEssAmount != nullptr);
    jassert (deEssFreqHz != nullptr);
    jassert (deEssWidth != nullptr);
    jassert (deEssListen != nullptr);
    jassert (airDb != nullptr);
    jassert (compAmount != nullptr);
    jassert (doubleAmount != nullptr);
    jassert (doubleDetuneCents != nullptr);
    jassert (doubleWidth != nullptr);
    jassert (mixPercent != nullptr);
    jassert (outputDb != nullptr);

    // M2 default resolution: user "Default" preset > factory "Default"
    // preset > the ParameterLayout defaults apvts was just constructed
    // with above (see PresetManager::applyStartupDefault()'s docs).
    presetManager.applyStartupDefault();

    latencyReporter.startTimer (100);
}

SeraphAudioProcessor::~SeraphAudioProcessor()
{
    latencyReporter.stopTimer();
}

void SeraphAudioProcessor::reportPendingLatency()
{
    const std::lock_guard<std::recursive_mutex> lock (latencyReportMutex);

    // Read under the lock: a value read before it could be older than the one
    // a concurrent prepareToPlay() has just reported.
    const auto pending = pendingLatencySamples.load (std::memory_order_relaxed);

    if (pending != reportedLatencySamples)
    {
        reportedLatencySamples = pending;
        reportedLatencyForAudio.store (pending, std::memory_order_relaxed);
        setLatencySamples (pending);
    }
}

//==============================================================================
juce::AudioProcessorValueTreeState::ParameterLayout SeraphAudioProcessor::createParameterLayout()
{
    return srph::createParameterLayout();
}

//==============================================================================
const juce::String SeraphAudioProcessor::getName() const
{
    return JucePlugin_Name;
}

bool SeraphAudioProcessor::acceptsMidi() const
{
    return false;
}

bool SeraphAudioProcessor::producesMidi() const
{
    return false;
}

bool SeraphAudioProcessor::isMidiEffect() const
{
    return false;
}

double SeraphAudioProcessor::getTailLengthSeconds() const
{
    return 0.0;
}

int SeraphAudioProcessor::getNumPrograms()
{
    return 1;
}

int SeraphAudioProcessor::getCurrentProgram()
{
    return 0;
}

void SeraphAudioProcessor::setCurrentProgram (int)
{
}

const juce::String SeraphAudioProcessor::getProgramName (int)
{
    return {};
}

void SeraphAudioProcessor::changeProgramName (int, const juce::String&)
{
}

//==============================================================================
void SeraphAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    juce::dsp::ProcessSpec spec;
    spec.sampleRate = sampleRate;
    spec.maximumBlockSize = static_cast<juce::uint32> (samplesPerBlock);
    spec.numChannels = static_cast<juce::uint32> (getTotalNumOutputChannels());

    // Seed the engine's parameters from the current APVTS state before
    // prepare() primes filter coefficients, so the very first block after
    // prepareToPlay() already reflects the host/session's actual parameter
    // values rather than the engine's built-in defaults.
    pushParametersToEngine();

    engine.prepare (spec);

    // v0.3.0: the chain can now report latency - the doubler's Shift mode is
    // a phase vocoder and the de-esser's lookahead is a real delay. In the
    // default configuration (Classic mode, no lookahead) this is still 0.
    // See docs/architecture.md.
    //
    // prepareToPlay() may run on any non-audio thread, so it shares
    // latencyReportMutex with the message-thread reporter.
    const auto latency = engine.getLatencySamples();

    bypassRing.setSize (juce::jmax (1, static_cast<int> (spec.numChannels)),
                        engine.getMaximumLatencySamples() + 16, false, true, false);
    bypassWritePosition = 0;

    {
        const std::lock_guard<std::recursive_mutex> lock (latencyReportMutex);
        pendingLatencySamples.store (latency, std::memory_order_relaxed);
        reportedLatencySamples = latency;
        reportedLatencyForAudio.store (latency, std::memory_order_relaxed);
        setLatencySamples (latency);
    }
}

void SeraphAudioProcessor::pushParametersToEngine()
{
    // A host or a hand-edited state can deliver NaN, which jlimit() passes
    // straight through into filter coefficients. A non-finite value is
    // skipped, so the engine keeps the last good one.
    const auto apply = [] (const std::atomic<float>* parameter, auto&& setter)
    {
        const auto value = parameter->load (std::memory_order_relaxed);

        if (std::isfinite (value))
            setter (value);
    };

    apply (deEssAmount, [this] (float v) { engine.setDeEssAmountProportion (v * 0.01f); });
    apply (deEssFreqHz, [this] (float v) { engine.setDeEssFrequencyHz (v); });
    apply (deEssWidth, [this] (float v) { engine.setDeEssWidthProportion (v * 0.01f); });
    apply (deEssListen, [this] (float v) { engine.setDeEssListenEnabled (v >= 0.5f); });
    apply (deEssLink, [this] (float v) { engine.setDeEssLinkEnabled (v >= 0.5f); });
    apply (deEssKnee, [this] (float v) { engine.setDeEssKneeDb (v); });
    apply (deEssMode, [this] (float v) { engine.setDeEssRelativeEnabled (v >= 0.5f); });
    apply (deEssLookahead, [this] (float v) { engine.setDeEssLookaheadMs (v); });
    apply (airDb, [this] (float v) { engine.setAirDb (v); });
    apply (airFreq, [this] (float v) { engine.setAirFrequencyChoice (static_cast<int> (std::lround (v))); });
    apply (compAmount, [this] (float v) { engine.setCompAmountProportion (v * 0.01f); });
    apply (compLink, [this] (float v) { engine.setCompLinkEnabled (v >= 0.5f); });
    apply (doubleAmount, [this] (float v) { engine.setDoubleAmountProportion (v * 0.01f); });
    apply (doubleDetuneCents, [this] (float v) { engine.setDoubleDetuneCents (v); });
    apply (doubleWidth, [this] (float v) { engine.setDoubleWidthProportion (v * 0.01f); });
    apply (doubleMode, [this] (float v)
    {
        engine.setDoubleMode (static_cast<Doubler::Mode> (juce::jlimit (0, 2, static_cast<int> (std::lround (v)))));
    });
    apply (doubleHumanize, [this] (float v) { engine.setDoubleHumanizeProportion (v * 0.01f); });
    apply (doubleFormant, [this] (float v) { engine.setDoubleFormantPreserveEnabled (v >= 0.5f); });
    apply (mixPercent, [this] (float v) { engine.setMixProportion (v * 0.01f); });
    apply (outputDb, [this] (float v) { engine.setOutputDb (v); });
}

void SeraphAudioProcessor::releaseResources()
{
}

void SeraphAudioProcessor::reset()
{
    engine.reset();
    bypassRing.clear();
    bypassWritePosition = 0;
}

void SeraphAudioProcessor::feedBypassRing (const juce::AudioBuffer<float>& buffer) noexcept
{
    const auto capacity = bypassRing.getNumSamples();
    const auto numSamples = buffer.getNumSamples();

    if (capacity < 2 || numSamples == 0)
        return;

    for (int channel = 0; channel < juce::jmin (buffer.getNumChannels(), bypassRing.getNumChannels()); ++channel)
    {
        const auto* data = buffer.getReadPointer (channel);
        auto* ring = bypassRing.getWritePointer (channel);
        auto position = bypassWritePosition;

        for (int sample = 0; sample < numSamples; ++sample)
        {
            ring[position] = std::isfinite (data[sample]) ? data[sample] : 0.0f;

            if (++position >= capacity)
                position = 0;
        }
    }

    bypassWritePosition = (bypassWritePosition + numSamples) % capacity;
}

bool SeraphAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto mono = juce::AudioChannelSet::mono();
    const auto stereo = juce::AudioChannelSet::stereo();

    const auto mainOut = layouts.getMainOutputChannelSet();
    const auto mainIn = layouts.getMainInputChannelSet();

    if (mainOut != mono && mainOut != stereo)
        return false;

    if (mainOut != mainIn)
        return false;

    return true;
}

void SeraphAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    // Buses are constrained to in == out (mono or stereo), so this is
    // normally a no-op, but it's cheap insurance against stray channels.
    for (auto channel = totalNumInputChannels; channel < totalNumOutputChannels; ++channel)
        buffer.clear (channel, 0, buffer.getNumSamples());

    pushParametersToEngine();
    feedBypassRing (buffer);

    juce::dsp::AudioBlock<float> block (buffer);
    engine.process (block);

    // Publish the (possibly just-changed) latency. Only the message thread
    // may call setLatencySamples(): see reportPendingLatency().
    pendingLatencySamples.store (engine.getLatencySamples(), std::memory_order_relaxed);

    // M3 meter surface (issue #4): republish the engine's per-block gain
    // reduction readings as relaxed atomics for the GUI's needle meters -
    // plain stores, nothing the allocation guard or the RT contract cares
    // about.
    deEssGainReductionMeterDb.store (engine.getDeEssGainReductionDb(), std::memory_order_relaxed);
    compGainReductionMeterDb.store (engine.getCompGainReductionDb(), std::memory_order_relaxed);

    // Wave-3 VU surface: per-channel post-chain output peaks for the
    // editor's two needle dials. getMagnitude() is a plain scan of the
    // buffer (no allocation, no locks); mono publishes the single
    // channel's reading on both sides so the dials stay honest. Guards
    // read the BUFFER's real channel count, not the negotiated bus
    // layout - a host (or test) may legally hand a narrower buffer than
    // the layout advertises, and indexing past getNumChannels() is UB.
    const auto numSamples = buffer.getNumSamples();
    const auto numBufferChannels = buffer.getNumChannels();
    const auto peakL = numBufferChannels > 0 && numSamples > 0
                           ? buffer.getMagnitude (0, 0, numSamples) : 0.0f;
    const auto peakR = numBufferChannels > 1 && numSamples > 0
                           ? buffer.getMagnitude (1, 0, numSamples) : peakL;
    outputPeakLinearL.store (peakL, std::memory_order_relaxed);
    outputPeakLinearR.store (peakR, std::memory_order_relaxed);
}

//==============================================================================
bool SeraphAudioProcessor::hasEditor() const
{
    return true;
}

juce::AudioProcessorEditor* SeraphAudioProcessor::createEditor()
{
    return new SeraphAudioProcessorEditor (*this);
}

//==============================================================================
void SeraphAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();

    // State schema versioning, introduced in v0.3.0 (SOTA DSP brief ss4).
    // States written by v0.1.x/v0.2.0 carry no such attribute at all and are
    // therefore schema version 1 by absence; see setStateInformation() below
    // for why version 1 needs no value rewriting.
    state.setProperty (stateVersionProperty, stateSchemaVersion, nullptr);

    const std::unique_ptr<juce::XmlElement> xml (state.createXml());
    copyXmlToBinary (*xml, destData);
}

int SeraphAudioProcessor::readStateSchemaVersion (const juce::ValueTree& state) noexcept
{
    // Absent attribute => a pre-v0.3.0 state, which is schema version 1.
    return static_cast<int> (state.getProperty (stateVersionProperty, 1));
}

void SeraphAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    const std::unique_ptr<juce::XmlElement> xmlState (getXmlFromBinary (data, sizeInBytes));

    if (xmlState == nullptr || ! xmlState->hasTagName (apvts.state.getType()))
        return;

    // Migration from schema version 1 (v0.1.x/v0.2.0) needs no value rewriting:
    // replaceState() resets every parameter whose PARAM child is absent to its
    // default, and each parameter added in v0.3.0 defaults to the value that
    // reproduces v0.2.0 behaviour. tests/StateTests.cpp pins this.
    apvts.replaceState (juce::ValueTree::fromXml (*xmlState));
}

void SeraphAudioProcessor::processBlockBypassed (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;

    const auto numSamples = buffer.getNumSamples();
    const auto totalNumInputChannels = getTotalNumInputChannels();
    const auto totalNumOutputChannels = getTotalNumOutputChannels();

    for (auto channel = totalNumInputChannels; channel < totalNumOutputChannels; ++channel)
        if (channel < buffer.getNumChannels())
            buffer.clear (channel, 0, numSamples);

    const auto capacity = bypassRing.getNumSamples();
    const auto ringChannels = bypassRing.getNumChannels();

    if (capacity < 2 || numSamples == 0)
        return;

    const auto delay = juce::jlimit (0, capacity - 1, reportedLatencyForAudio.load (std::memory_order_relaxed));
    const auto channels = juce::jmin (buffer.getNumChannels(), ringChannels);
    const auto startPosition = bypassWritePosition;

    // The ring is written before it is read, so delay 0 returns the input
    // sample unchanged (bit-exact pass-through) and the line stays warm.
    for (int channel = 0; channel < channels; ++channel)
    {
        auto* data = buffer.getWritePointer (channel);
        auto* ring = bypassRing.getWritePointer (channel);
        auto position = startPosition;

        for (int sample = 0; sample < numSamples; ++sample)
        {
            ring[position] = data[sample];

            auto readPosition = position - delay;

            if (readPosition < 0)
                readPosition += capacity;

            data[sample] = ring[readPosition];

            if (++position >= capacity)
                position = 0;
        }
    }

    bypassWritePosition = (startPosition + numSamples) % capacity;
}

//==============================================================================
// This creates new instances of the plugin.
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter()
{
    return new SeraphAudioProcessor();
}
