#include "harmonic_product/HarmonicControlProcessor.h"
#include "harmonic_product/Presets.h"
#include "harmonic_product/ui/HarmonicLabPanel.h"

#include <chrono>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace round188alloc
{
extern thread_local bool enabled;
extern thread_local unsigned calls;
}

namespace
{
void require(bool pass, const char* message)
{
    if (!pass) throw std::runtime_error(message);
}

void set(HarmonicControlAudioProcessor& dsp, const char* id, float raw)
{
    auto* parameter = dsp.parameters.getParameter(id);
    require(parameter != nullptr,"Missing parameter");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(raw));
}

template <typename Sample>
std::unique_ptr<HarmonicControlAudioProcessor> processor(int channels)
{
    auto dsp = std::make_unique<HarmonicControlAudioProcessor>();
    auto layout = dsp->getBusesLayout();
    const auto bus = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    layout.getChannelSet(true,0) = bus;
    layout.getChannelSet(false,0) = bus;
    require(dsp->setBusesLayout(layout),"Cannot set layout");
    dsp->setProcessingPrecision(std::is_same_v<Sample,double> ? juce::AudioProcessor::doublePrecision
                                                             : juce::AudioProcessor::singlePrecision);
    set(*dsp,amplab::harmonicOrdersEnable,1.0f);
    return dsp;
}

struct Bench
{
    double elapsed = 0, maximum = 0;
};

template <typename Sample>
std::vector<Sample> run(HarmonicControlAudioProcessor& dsp, int channels, const std::vector<Sample>& source,
                        int nominalBlock, bool variable, Bench* timing = nullptr)
{
    std::vector<Sample> result(source.size());
    juce::AudioBuffer<Sample> buffer(channels,nominalBlock);
    juce::MidiBuffer midi;
    for (std::size_t offset = 0; offset < source.size();)
    {
        const auto requested = variable ? 17+(offset%static_cast<std::size_t>(nominalBlock-16))
                                        : static_cast<std::size_t>(nominalBlock);
        const auto count = std::min(requested,source.size()-offset);
        buffer.setSize(channels,static_cast<int>(count),false,false,true);
        for (int channel = 0; channel < channels; ++channel)
            buffer.copyFrom(channel,0,source.data()+offset,static_cast<int>(count));
        round188alloc::calls = 0;
        round188alloc::enabled = true;
        const auto start = std::chrono::steady_clock::now();
        dsp.processBlock(buffer,midi);
        const auto end = std::chrono::steady_clock::now();
        round188alloc::enabled = false;
        require(round188alloc::calls == 0,"Audio callback allocated");
        for (int channel = 0; channel < channels; ++channel)
        {
            const auto* rendered = buffer.getReadPointer(channel);
            for (std::size_t i = 0; i < count; ++i)
                require(std::isfinite(rendered[i]),"Non-finite output");
        }
        if (timing != nullptr)
        {
            const auto elapsed = std::chrono::duration<double>(end-start).count();
            timing->elapsed += elapsed;
            timing->maximum = std::max(timing->maximum,elapsed);
        }
        std::copy_n(buffer.getReadPointer(0),count,result.data()+offset);
        offset += count;
    }
    return result;
}

template <typename Sample>
void exercise(double rate, int channels)
{
    constexpr int block = 256;
    auto dsp = processor<Sample>(channels);
    set(*dsp,amplab::harmonicOrderAmplitudeIds[3],0.3f);
    set(*dsp,amplab::harmonicOrderPhaseIds[3],-83.0f);
    set(*dsp,amplab::harmonicOrderAmplitudeIds[8],0.6f);
    set(*dsp,amplab::harmonicOrderPhaseIds[8],170.0f);
    dsp->prepareToPlay(rate,block);
    const auto pdc = dsp->getLatencySamples();
    require(pdc > 256,"New route had no PDC");
    std::vector<Sample> input(static_cast<std::size_t>(pdc*3 + rate*0.11));
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<Sample>(0.55 * std::cos(2*juce::MathConstants<double>::pi*500*i/rate));
    input[31] = std::numeric_limits<Sample>::quiet_NaN();
    input[79] = std::numeric_limits<Sample>::infinity();

    Bench timing;
    const auto fixed = run(*dsp,channels,input,block,false,&timing);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    const auto variable = run(*dsp,channels,input,block,true);
    for (std::size_t i = 0; i < input.size(); ++i)
        require(std::abs(fixed[i]-variable[i]) < static_cast<Sample>(4e-6),"Block partition changed output");

    set(*dsp,"input_db",6.0f);
    set(*dsp,"gain_match",1.0f);
    set(*dsp,amplab::harmonicOrdersWet,0.0f);
    set(*dsp,amplab::harmonicOrdersDry,1.0f);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    std::fill(input.begin(),input.end(),Sample{});
    input[19] = static_cast<Sample>(0.27);
    const auto dry = run(*dsp,channels,input,block,true);
    for (std::size_t i = 0; i < input.size(); ++i)
        require(dry[i] == (i == static_cast<std::size_t>(pdc+19) ? input[19] : Sample{}),"Dry delay/link mismatch");

    set(*dsp,amplab::harmonicOrdersDry,0.0f);
    set(*dsp,amplab::harmonicOrdersWet,1.0f);
    set(*dsp,amplab::harmonicOrdersMaster,0.0f);
    set(*dsp,"bypass",1.0f);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    const auto bypass = run(*dsp,channels,input,block,false);
    require(bypass == dry,"Bypass does not equal latency-aligned dry");
    set(*dsp,"bypass",0.0f);
    const auto muted = run(*dsp,channels,input,block,false);
    require(std::all_of(muted.begin(),muted.end(),[](Sample x){ return x == Sample{}; }),"Master zero leaked wet");

    set(*dsp,"hc_mode",1.0f);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    require(dsp->getLatencySamples() != pdc && dsp->getTailLengthSeconds() == 0.0,"RMS mode used HC Order Engine");

    constexpr double ms = 1000.0;
    std::cout << rate << " " << channels << "ch " << (std::is_same_v<Sample,double> ? "double" : "float")
              << " pdc=" << pdc
              << " elapsed_ms=" << timing.elapsed*ms
              << " max_callback_ms=" << timing.maximum*ms
              << " rendered_seconds=" << static_cast<double>(input.size())/rate << '\n';
}

void testPresets(const juce::File& directory)
{
    const auto presets = harmonicui::PresetManager::scan(directory);
    require(presets.size() >= 3,"Expected the trial presets");
    auto dsp = processor<double>(2);
    for (const auto& file : presets)
    {
        const auto tree = harmonicui::PresetManager::load(file);
        require(tree.isValid(),"Trial preset wrapper could not be loaded");
        dsp->restoreParameterState(tree);
        dsp->prepareToPlay(48000.0,256);
        require(dsp->getLatencySamples() > 256,"Trial preset did not select the order engine");
        for (const auto& item : tree)
        {
            const auto id = item.getProperty("id").toString();
            const auto* raw = dsp->parameters.getRawParameterValue(id);
            require(raw != nullptr,"Unknown ID in trial preset");
            const auto expected = item.getProperty("value").toString().getFloatValue();
            require(std::abs(raw->load()-expected) < 0.001f,"Trial preset did not restore a parameter");
        }
    }
}

void testPhaseWrap()
{
    constexpr int block = 256;
    auto dsp = processor<double>(1);
    set(*dsp,amplab::harmonicOrderAmplitudeIds[0],0.0f);
    set(*dsp,amplab::harmonicOrderAmplitudeIds[1],1.0f);
    set(*dsp,amplab::harmonicOrderPhaseIds[1],-180.0f);
    dsp->prepareToPlay(48000.0,block);
    juce::AudioBuffer<double> buffer(1,block);
    juce::MidiBuffer midi;
    const auto delay = dsp->getLatencySamples();
    for (int start = 0; start < 12000; start += block)
    {
        if (start == block*24)
            set(*dsp,amplab::harmonicOrderPhaseIds[1],180.0f);
        for (int i = 0; i < block; ++i)
            buffer.setSample(0,i,0.6*std::cos(2*juce::MathConstants<double>::pi*500*(start+i)/48000));
        dsp->processBlock(buffer,midi);
        if (start >= block*20)
            for (int i = 0; i < block; ++i)
            {
                const auto expected = -0.36*std::cos(2*juce::MathConstants<double>::pi*1000*(start+i-delay)/48000);
                require(std::abs(buffer.getSample(0,i)-expected) < 0.002,"Phase wrap disrupted the signal");
            }
    }
}

void testShapingReference()
{
    amplab::HarmonicOrderShaping filter;
    amplab::OrderShapingSettings config;
    config.enabled = true;
    config.compensate = true;
    config.pre = {{
        {amplab::OrderEqType::lowShelf,120.0f,4.0f,0.7071f},
        {amplab::OrderEqType::bell,400.0f,-5.0f,0.9f},
        {amplab::OrderEqType::bell,2300.0f,2.0f,1.4f},
        {amplab::OrderEqType::highShelf,7500.0f,-3.0f,0.7071f},
    }};
    for (auto rate : {44100.0,48000.0,96000.0,192000.0})
    {
        filter.prepare(rate,8);
        filter.set(config);
        for (int i = 0; i < 8192; ++i)
        {
            filter.advancePre();
            filter.advancePost();
            const auto input = i == 0 ? 0.75 : 0.0;
            const auto y = filter.post(filter.pre(input,0),0);
            require(std::abs(y-input) < 5e-12,"Four paired filters color a linear signal");
            require(filter.post(filter.pre(0.0,1),1) == 0.0,"Filter history crossed channels");
        }
    }
    config.clip = amplab::OrderClipType::hard;
    config.positiveCeiling = 0.25f;
    config.negativeCeiling = 0.5f;
    filter.reset();
    filter.set(config);
    require(filter.clip(1.0) == 0.25 && filter.clip(-1.0) == -0.5,"Hard clip ceiling");
    config.clip = amplab::OrderClipType::soft;
    filter.set(config);
    for (int i = 0; i < 20000; ++i)
        filter.advanceClip();
    require(filter.clip(0.1) == 0.1 && filter.clip(0.3) > 0.165 && filter.clip(0.3) < 0.25,
            "Soft clip knee or ceiling");
}

void testDynamicMemory()
{
    for (const auto rate : {44100.0,48000.0,96000.0,192000.0})
    {
        amplab::HarmonicOrderState core;
        core.prepare(rate);
        amplab::OrderDynamicsSettings dynamics;
        dynamics.enabled = true;
        dynamics.stereoLink = false;
        amplab::OrderMemorySettings memory;
        core.set(dynamics,memory);
        std::array<double,2> frame {};
        for (int i = 0; i < static_cast<int>(rate); ++i)
        {
            frame = {0.5,0.025};
            core.process(frame,2);
        }
        const auto expected = 0.5 * std::pow(10.0,-(20*std::log10(0.5)+18.0)/40.0);
        require(std::abs(frame[0]-expected)<1e-8 && frame[1]==0.025,"Independent steady-state compression");

        core.reset();
        dynamics.stereoLink = true;
        core.set(dynamics,memory);
        for (int i = 0; i < static_cast<int>(rate); ++i)
        {
            frame = {0.5,0.025};
            core.process(frame,2);
        }
        require(std::abs(frame[1]/0.025-frame[0]/0.5)<1e-12,"Linked envelope was not shared");

        dynamics.enabled = false;
        memory.enabled = true;
        memory.amount = 1.0f;
        core.reset();
        core.set(dynamics,memory);
        frame = {0.85,-0.85};
        core.process(frame,2);
        frame = {0.1,0.1};
        core.process(frame,2);
        require(std::abs(frame[0]-frame[1])>0.1,"Distinct histories did not change the same input");
        for (int i = 0; i < static_cast<int>(0.75*rate); ++i)
        {
            frame = {};
            core.process(frame,2);
        }
        require(std::abs(frame[0])+std::abs(frame[1])<1e-7,"Memory state leaked DC at silence");
        core.reset();
        core.set(dynamics,memory);
        frame = {0.07,0.07};
        core.process(frame,2);
        require(frame[0]==frame[1],"Reset kept separate channel history");

        const auto increment = [&](float milliseconds)
        {
            core.reset();
            memory.rateMs = milliseconds;
            core.set(dynamics,memory);
            std::array<double,2> step {0.9,0.9};
            core.process(step,2);
            return core.memoryState(0);
        };
        const auto immediate = increment(0.0f);
        const auto rateDependent = increment(8.0f);
        require(immediate>0.6 && rateDependent>0.0 && rateDependent<0.01,
                "Rate-dependent memory did not limit the first update");
    }

    auto dsp = processor<float>(2);
    set(*dsp,amplab::orderDynEnableId,1.0f);
    set(*dsp,amplab::orderMemEnableId,1.0f);
    set(*dsp,amplab::orderMemAmountId,0.75f);
    set(*dsp,amplab::orderDynSagId,1.0f);
    set(*dsp,amplab::orderDynBiasId,1.0f);
    dsp->prepareToPlay(48000.0,256);
    std::vector<float> input(24000);
    for (std::size_t i = 0; i < input.size(); ++i)
        input[i] = static_cast<float>(0.75*std::cos(2*juce::MathConstants<double>::pi*400*i/48000.0));
    input[100] = 1e12f;
    (void)run(*dsp,2,input,256,true);
}

template <typename Sample>
void testCombined(double rate, int channels)
{
    constexpr int block = 256;
    auto dsp = processor<Sample>(channels);
    set(*dsp,amplab::harmonicOrderAmplitudeIds[1],0.4f);
    set(*dsp,amplab::harmonicOrderAmplitudeIds[9],0.2f);
    set(*dsp,amplab::orderShapingEnableId,1.0f);
    set(*dsp,amplab::orderShapingClipId,1.0f);
    set(*dsp,amplab::orderShapingPositiveId,0.54f);
    set(*dsp,amplab::orderDynEnableId,1.0f);
    set(*dsp,amplab::orderDynSagId,0.2f);
    set(*dsp,amplab::orderMemEnableId,1.0f);
    set(*dsp,amplab::orderMemAmountId,0.5f);
    set(*dsp,amplab::orderInteractionEnableId,1.0f);
    set(*dsp,amplab::orderInteractionSumId,0.8f);
    set(*dsp,amplab::orderInteractionDifferenceId,-0.7f);
    set(*dsp,amplab::orderInteractionCubicId,0.4f);
    set(*dsp,amplab::orderOscillatorEnableId,1.0f);
    set(*dsp,amplab::orderTopologySagCurvatureId,0.8f);
    set(*dsp,amplab::orderTopologyMemoryAmplitudeId,0.7f);
    set(*dsp,amplab::orderTopologyMemoryPhaseId,-30.0f);
    set(*dsp,amplab::orderTopologyParallelBlendId,0.35f);
    set(*dsp,amplab::orderTopologyFeedbackGainId,0.8f);
    set(*dsp,amplab::orderTopologyModeId,2.0f);
    dsp->prepareToPlay(rate,block);
    const auto delay = dsp->getLatencySamples();
    require(dsp->getTailLengthSeconds() >= 1.0,"Subharmonics did not report their tail");
    const auto duration = 0.32;
    std::vector<Sample> input(static_cast<std::size_t>(duration*rate));
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        const auto radians = 2*juce::MathConstants<double>::pi*i/rate;
        input[i] = static_cast<Sample>(0.7*std::cos(160*radians) + 0.1*std::sin(2875*radians));
    }
    input[100] = std::numeric_limits<Sample>::quiet_NaN();
    input[151] = std::numeric_limits<Sample>::infinity();
    Bench timing;
    const auto first = run(*dsp,channels,input,block,true,&timing);
    set(*dsp,amplab::orderTopologyModeId,1.0f);
    set(*dsp,amplab::orderOscillatorEnableId,2.0f);
    set(*dsp,amplab::orderInteractionSplitId,4000.0f);
    const auto second = run(*dsp,channels,input,block,true);
    require(first != second && dsp->getLatencySamples() == delay,"Changing topology did not preserve PDC");
    set(*dsp,amplab::orderOscillatorEnableId,3.0f);
    require(dsp->getTailLengthSeconds() == amplab::HarmonicOrderThirdOscillator::tailSeconds,
            "Third-frequency tail was not reported");
    (void)run(*dsp,channels,input,block,true);
    set(*dsp,amplab::orderOscillatorEnableId,1.0f);
    set(*dsp,amplab::orderInteractionSplitId,1200.0f);
    set(*dsp,amplab::orderTopologyModeId,2.0f);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    const auto reset = run(*dsp,channels,input,block,true);
    require(first == reset,"Combined modes kept state after release and prepare");
    std::cout << "Combined " << rate << " " << channels << "ch "
              << (std::is_same_v<Sample,double> ? "double" : "float")
              << " processing seconds per second " << timing.elapsed/duration
              << " maximum block ms " << 1000*timing.maximum << '\n';
}

void testLabLayout()
{
    const auto processorUnderTest = processor<float>(2);
    std::array<bool,harmonicui::signalModules.size()> present {};
    const auto& list = processorUnderTest->getParameters();
    for (auto index = 107; index < list.size(); ++index)
    {
        const auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(list[index]);
        require(parameter != nullptr,"Order parameter is not ranged");
        const auto module = harmonicui::HarmonicLabPanel::moduleFor(parameter->getParameterID());
        require(module.has_value(),"Order parameter is missing from the signal-flow panel");
        present[static_cast<std::size_t>(*module)] = true;
    }
    require(std::all_of(present.begin(),present.end(),[](bool value) { return value; }),
            "A signal-flow module is empty");
    harmonicui::HarmonicLabPanel panel(*processorUnderTest);
    panel.setSize(640,450);
    panel.setSize(900,780);
}

void testFinalPeakProtection()
{
    auto dsp = processor<double>(2);
    constexpr int block = 256;
    constexpr double rate = 48000.0;
    set(*dsp,amplab::harmonicOrdersDry,0.8f);
    set(*dsp,amplab::orderPeakEnableId,1.0f);
    set(*dsp,amplab::orderPeakCeilingId,-3.0f);
    dsp->prepareToPlay(rate,block);
    const auto delay = dsp->getLatencySamples();
    const auto baseDelay = amplab::HarmonicOrderOutput<double>::latency;
    std::vector<double> source(static_cast<std::size_t>(rate/3.0));
    for (std::size_t i = 0; i < source.size(); ++i)
        source[i] = 0.8*std::cos(2*juce::MathConstants<double>::pi*2011.0*i/rate);
    const auto output = run(*dsp,2,source,block,true);
    const auto limit = std::pow(10.0,-3.0/20.0);
    for (const auto value : output)
        require(std::abs(value) <= limit,"Final peak guard allowed a sample above its ceiling");
    dsp->releaseResources();
    set(*dsp,"delta_mode",1.0f);
    dsp->prepareToPlay(rate,block);
    const auto delta = run(*dsp,2,source,block,false);
    for (std::size_t i = static_cast<std::size_t>(delay); i < output.size(); ++i)
        require(std::abs(delta[i]-(output[i]-source[i-delay])) < 1.0e-11,"Final peak delta time alignment");
    dsp->releaseResources();
    set(*dsp,"bypass",1.0f);
    dsp->prepareToPlay(rate,block);
    const auto bypass = run(*dsp,2,source,block,true);
    for (std::size_t i = static_cast<std::size_t>(delay); i < bypass.size(); ++i)
        require(bypass[i] == source[i-delay],"Peak protection bypass did not preserve PDC");
    set(*dsp,amplab::orderPeakEnableId,0.0f);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    require(dsp->getLatencySamples()+baseDelay == delay,"Peak protection PDC delta");
}
}

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    try
    {
        testPhaseWrap();
        testShapingReference();
        testDynamicMemory();
        testLabLayout();
        testFinalPeakProtection();
        if (argc > 1)
            testPresets(juce::File(juce::String::fromUTF8(argv[1])));
        for (const auto rate : {44100.0,48000.0,96000.0,192000.0})
            for (const auto channels : {1,2})
            {
                exercise<float>(rate,channels);
                exercise<double>(rate,channels);
                testCombined<float>(rate,channels);
                testCombined<double>(rate,channels);
            }
    }
    catch (const std::exception& e)
    {
        std::cerr << e.what() << '\n';
        return 1;
    }
    return 0;
}
