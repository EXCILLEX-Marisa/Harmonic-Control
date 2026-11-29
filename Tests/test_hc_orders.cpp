#include "harmonic_product/HarmonicControlProcessor.h"
#include "harmonic_product/Presets.h"
#include "harmonic_product/ui/HarmonicLabPanel.h"
#include "hc_phase_reference.h"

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

void testPhaseReference()
{
    constexpr auto radians = amplab::orderPi/180.0;
    for (auto rate : {44100.0,48000.0,96000.0,192000.0})
        for (const auto& arc : hcPhaseReference::arcs)
        {
            amplab::HarmonicPhaseRamp ramp;
            const auto length = static_cast<int>(rate*0.010);
            ramp.setRate(rate);
            ramp.setTarget(arc.start*radians,true);
            const auto first = ramp.next();
            ramp.setTarget(arc.end*radians,false);
            for (int n = 1; n <= length; ++n)
            {
                const auto value = ramp.next();
                require(std::abs(std::abs(value)-1.0) < 2.0e-12,"Phase slew changed magnitude");
                if (rate != 48000.0)
                    continue;
                const std::array positions {0,1,120,240,360,480};
                for (std::size_t i = 0; i < positions.size(); ++i)
                    if (n == positions[i])
                        require(std::abs(value-std::complex<double>(arc.xy[2*i],arc.xy[2*i+1])) < 1.0e-12,
                                "Phase slew disagrees with the Python arc");
            }
            require(std::abs(first-std::complex<double>(arc.xy[0],arc.xy[1])) < 1.0e-12,"Wrong initial phase");
        }

    constexpr int rate = 48000, block = 240, period = 48;
    std::vector<double> shifted(12000), input(shifted.size());
    const auto omega = 2.0*amplab::orderPi/period;
    for (std::size_t i = 0; i < input.size(); ++i)
    {
        input[i] = 0.90*std::cos(omega*i);
        shifted[i] = 0.90*std::cos(omega*i+0.37);
    }
    const auto measure = [omega](const auto& render, int delay, std::size_t order)
    {
        std::complex<double> coefficient {};
        for (int i = 7200; i < 12000; ++i)
            coefficient += render[static_cast<std::size_t>(i)]*std::polar(1.0,-omega*order*(i-delay));
        return coefficient*(2.0/4800.0);
    };

    auto dsp = processor<double>(1);
    set(*dsp,amplab::orderPhaseReferenceId,1.0f);
    set(*dsp,amplab::orderPhaseSlopeId,23.0f);
    set(*dsp,amplab::orderPhaseCurvatureId,-2.5f);
    set(*dsp,amplab::orderPhaseOddEvenId,40.0f);
    for (std::size_t k = 0; k < amplab::harmonicOrderCount; ++k)
    {
        set(*dsp,amplab::harmonicOrderAmplitudeIds[k],0.17f);
        set(*dsp,amplab::harmonicOrderPhaseIds[k],k == 0 ? 33.0f : static_cast<float>(k)*7.0f-30.0f);
    }
    dsp->prepareToPlay(rate,block);
    const auto delay = dsp->getLatencySamples();
    const auto relative = run(*dsp,1,input,block,false);
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    const auto displaced = run(*dsp,1,shifted,block,true);

    set(*dsp,amplab::orderPhaseReferenceId,0.0f);
    for (std::size_t k = 0; k < amplab::harmonicOrderCount; ++k)
        set(*dsp,amplab::harmonicOrderPhaseIds[k],static_cast<float>(hcPhaseReference::distribution[k]));
    dsp->releaseResources();
    dsp->prepareToPlay(rate,block);
    const auto absolute = run(*dsp,1,input,block,false);
    for (std::size_t k = 1; k <= amplab::harmonicOrderCount; ++k)
    {
        const auto a = measure(relative,delay,k);
        const auto b = measure(displaced,delay,k);
        const auto expected = hcPhaseReference::distribution[k-1]*radians;
        require(std::abs(std::arg(a*std::polar(1.0,-expected))) < 0.02,"Order phase differs from Python reference");
        require(std::abs(a-measure(absolute,delay,k)) < 2.0e-6,"Absolute and equivalent relative settings render differently");
        const auto timeOrigin = std::arg(measure(displaced,delay,1)/measure(relative,delay,1));
        require(std::abs(std::arg(b/a*std::polar(1.0,-timeOrigin*k))) < 0.002,"Relative phase depended on time origin");
    }
}

void testPeakRmsAndSensitivity()
{
    using namespace amplab;
    HarmonicOrderState state;
    state.prepare(48000.0);
    OrderDetectorSettings detector;
    detector.mode = OrderDetectorMode::hybrid;
    state.set({}, {}, detector);
    for (const auto& segment : hcPhaseReference::envelopes)
    {
        for (int i = 0; i < segment.samples; ++i)
        {
            std::array<double,2> frame {segment.input,0.0};
            state.process(frame,1);
        }
        const auto reading = state.detectorReading(0);
        require(std::abs(reading.peak-segment.peak) < 1.0e-12,"Peak envelope disagrees with Python");
        require(std::abs(reading.rmsPower-segment.power) < 1.0e-12,"Energy envelope disagrees with Python");
    }

    OrderDynamicsSettings dynamics;
    dynamics.attackMs = dynamics.releaseMs = 80.0f;
    detector.peakAttackMs = 0.02f;
    detector.peakReleaseMs = 1000.0f;
    const auto measure = [&](const std::array<double,48>& signal, double scale = 1.0)
    {
        state.reset();
        state.set(dynamics,{},detector);
        for (std::size_t i = 0; i < 48000; ++i)
        {
            std::array<double,2> frame {scale*signal[i%signal.size()],0.0};
            state.process(frame,1);
        }
        return state.detectorReading(0);
    };
    std::array<std::array<double,48>,6> signals {};
    for (std::size_t i = 0; i < signals[0].size(); ++i)
    {
        const auto phase = 2.0*orderPi*i/48.0;
        signals[0][i] = std::cos(phase);
        signals[1][i] = i < 24 ? 1.0 : -1.0;
        signals[2][i] = 1.0-std::abs(static_cast<double>(i)/12.0-2.0);
        signals[3][i] = i == 47 ? 1.0 : 0.0;
        signals[4][i] = i < 12 ? std::cos(phase) : 0.0;
        signals[5][i] = (std::cos(phase) + std::cos(3.0*phase) + std::cos(7.0*phase))/3.0;
    }
    for (const auto& signal : signals)
    {
        double power = 0.0;
        for (auto x : signal)
            power += x*x/signal.size();
        const auto samePeak = measure(signal);
        const auto expected = 10.0*std::log10(power);
        require(std::abs(samePeak.peakDb()) < 0.05,"Equal-peak signal missed its peak");
        require(std::abs(samePeak.rmsDb()-expected) < 0.06,"RMS detector failed waveform calibration");
        require(std::abs((samePeak.peakDb()-samePeak.rmsDb())+expected) < 0.10,"Wrong crest factor");
        const auto sameRms = measure(signal,0.1/std::sqrt(power));
        require(std::abs(sameRms.rmsDb()+20.0) < 0.06,"Equal-RMS comparison changed RMS reading");
        require(std::abs(sameRms.peakDb()+20.0+expected) < 0.06,"Equal-RMS comparison missed peak change");
    }

    HarmonicOrderSensitivity response;
    response.prepare(48000.0);
    OrderSensitivitySettings settings;
    settings.target = OrderSensitivityTarget::both;
    settings.peak = settings.rms = 0.5f;
    settings.rangeDb = 12.0f;
    const auto gain = [&](OrderDetectorReading reading, OrderDetectorMode mode)
    {
        response.reset();
        response.set(settings,mode);
        auto out = HarmonicOrderSensitivity::unity();
        for (int i = 0; i < 24000; ++i)
            out = response.process(0,reading);
        return out;
    };
    const OrderDetectorReading low {0.2,0.01}, raisedPeak {0.4,0.01}, raisedRms {0.2,0.04};
    require(gain(low,OrderDetectorMode::peak) == gain(raisedRms,OrderDetectorMode::peak),"Peak-only listened to RMS");
    require(gain(low,OrderDetectorMode::rms) == gain(raisedPeak,OrderDetectorMode::rms),"RMS-only listened to peak");
    const auto base = gain(low,OrderDetectorMode::hybrid);
    require(gain(raisedPeak,OrderDetectorMode::hybrid).front() > base.front()
            && gain(raisedRms,OrderDetectorMode::hybrid).front() > base.front(),"Hybrid did not follow both detectors");
    require(gain({16.0,256.0},OrderDetectorMode::hybrid).back() <= std::pow(10.0,12.0/20.0)+1.0e-12,
            "Sensitivity exceeded configured range");
    require(gain(raisedPeak,OrderDetectorMode::legacy) == HarmonicOrderSensitivity::unity(),"Legacy sensitivity was active");
    settings.crest = 0.5f;
    settings.peak = settings.rms = 0.0f;
    require(gain(raisedPeak,OrderDetectorMode::hybrid).front() > gain(low,OrderDetectorMode::hybrid).front(),
            "Crest-only sensitivity did not follow crest");
    settings.tilt = 0.75f;
    settings.curvature = 0.25f;
    const auto tilted = gain(raisedPeak,OrderDetectorMode::hybrid);
    require(tilted[8] > tilted[0],"Positive sensitivity tilt did not emphasize high orders");

    state.reset();
    for (bool linked : {false,true})
    {
        dynamics.stereoLink = linked;
        state.set(dynamics,{},detector);
        for (int i = 0; i < 24000; ++i)
        {
            std::array frame {0.4,0.2};
            state.process(frame,2);
        }
        const auto left = state.detectorReading(0);
        const auto right = state.detectorReading(1);
        require(linked ? std::abs(left.rmsDb()-right.rmsDb()) < 0.01 : left.peakDb()-right.peakDb() > 5.9,
                "Detector stereo link produced the wrong reading");
    }

    // Changing the detector is independent of the four magnetic histories.
    for (auto model : {OrderMemoryModel::play,OrderMemoryModel::stop,OrderMemoryModel::preisach,OrderMemoryModel::jilesAtherton})
    {
        HarmonicOrderState control;
        control.prepare(48000.0);
        state.reset();
        OrderMemorySettings memory;
        memory.enabled = true;
        memory.amount = 0.7f;
        memory.model = model;
        control.set({},memory);
        for (int i = 0; i < 4096; ++i)
        {
            if (i % 1024 == 0)
            {
                detector.mode = static_cast<OrderDetectorMode>(i/1024);
                state.set({},memory,detector);
            }
            const auto x = 0.8*std::cos(2.0*orderPi*149.0*i/48000.0);
            std::array<double,2> switched {x,0.0}, legacy {x,0.0};
            state.process(switched,1);
            control.process(legacy,1);
            require(switched == legacy && state.memoryState(0) == control.memoryState(0),
                    "Detector mode switch changed magnetic history with neutral routing");
        }
    }
}

void testDynamicPhase()
{
    using namespace amplab;
    HarmonicPhaseModulator<harmonicOrderCount> modulator;
    modulator.prepare(48000.0);
    OrderPhaseSettings settings;
    settings.source = OrderPhaseModSource::memory;
    settings.depth = 30.0f;
    settings.tilt = 0.75f;
    for (const auto mode : {OrderPhaseModMode::uniform,OrderPhaseModMode::coherent,OrderPhaseModMode::weighted})
    {
        settings.mode = mode;
        modulator.reset();
        modulator.set(settings,0.0);
        auto previous = modulator.unity();
        for (int i = 0; i < 12000; ++i)
        {
            modulator.advance();
            const auto current = modulator.process(0,0.8,0.0,0.0);
            require(modulator.process(1,0.0,0.0,0.0) == modulator.unity(),"Phase leaked between channels");
            for (std::size_t k = 0; k < current.size(); ++k)
                require(std::abs(current[k]-previous[k]) < 0.010 && std::abs(std::abs(current[k])-1.0) < 1.0e-12,
                        "Modulating phase introduced a jump or amplitude change");
            previous = current;
        }
        for (std::size_t k = 0; k < previous.size(); ++k)
        {
            const auto weight = mode == OrderPhaseModMode::uniform ? (k == 0 ? 0.0 : 1.0)
                              : mode == OrderPhaseModMode::coherent ? static_cast<double>(k+1) : 1.0+0.75*k/9.0;
            require(std::abs(previous[k]-std::polar(1.0,24.0*(orderPi/180.0)*weight)) < 1.0e-8,
                    "Dynamic phase used the wrong order distribution");
            if (mode == OrderPhaseModMode::coherent)
                require(std::abs(previous[k]-std::pow(previous[0],k+1)) < 1.0e-12,
                        "Coherent modulation changed the relationship to H1");
        }
    }
    settings.source = OrderPhaseModSource::dynamics;
    settings.depth = 10.0f;
    settings.transient = 20.0f;
    modulator.set(settings,0.0);
    auto current = modulator.unity();
    for (int i = 0; i < 12000; ++i)
    {
        modulator.advance();
        current = modulator.process(0,0.9,0.5,0.4);
    }
    require(std::abs(std::arg(current.front())-13.0*(orderPi/180.0)) < 1.0e-8,
            "Dynamics and transient phase edges did not combine");
}

void testSensitivityProduct()
{
    using namespace amplab;
    constexpr int rate = 48000, block = 240;
    constexpr auto omega = 2.0*orderPi/48.0;
    auto dsp = processor<double>(1);
    set(*dsp,harmonicOrderAmplitudeIds[0],0.0f);
    set(*dsp,harmonicOrderAmplitudeIds[1],0.1f);
    set(*dsp,harmonicOrderAmplitudeIds[9],0.1f);
    set(*dsp,orderDetectorModeId,1.0f);
    set(*dsp,orderSensitivityReferenceId,0.0f);
    set(*dsp,orderSensitivityRangeId,18.0f);
    set(*dsp,orderSensitivityPeakId,1.0f);
    set(*dsp,orderSensitivityTiltId,0.75f);
    std::vector<double> input(19200);
    const auto render = [&](double inputAmplitude, bool variable)
    {
        for (std::size_t i = 0; i < input.size(); ++i)
            input[i] = inputAmplitude*std::cos(omega*i);
        dsp->releaseResources();
        dsp->prepareToPlay(rate,block);
        return run(*dsp,1,input,block,variable);
    };
    const auto tone = [&](const auto& output, int order)
    {
        double real = 0.0, imaginary = 0.0;
        for (std::size_t i = 14400; i < output.size(); ++i)
        {
            real += output[i]*std::cos(order*omega*i);
            imaginary += output[i]*std::sin(order*omega*i);
        }
        return std::hypot(real,imaginary)*(2.0/4800.0);
    };
    const auto quiet = render(1.15,false);
    const auto loud = render(1.8,true);
    const auto growth2 = tone(loud,2)/tone(quiet,2);
    const auto growth10 = tone(loud,10)/tone(quiet,10);
    require(growth2 > 1.35 && growth10 > growth2*1.20,"Unit-circle protection flattened dynamic harmonic drive");
    const auto fixed = render(1.8,false);
    require(fixed == loud,"Sensitivity changed with block partition");

    set(*dsp,orderSensitivityTargetId,1.0f);
    const auto offSaturation = render(1.8,false);
    set(*dsp,orderDetectorModeId,0.0f);
    require(offSaturation == render(1.8,true),"Saturation-only drive leaked with saturation off");
    set(*dsp,orderSaturationTypeId,1.0f);
    const auto noSensitivity = render(1.8,false);
    set(*dsp,orderDetectorModeId,1.0f);
    const auto saturation = render(1.8,true);
    require(tone(saturation,2) > 1.3*tone(noSensitivity,2),"Saturation target did not change its work point");
    set(*dsp,"bypass",1.0f);
    const auto bypass = render(1.8,true);
    const auto delay = static_cast<std::size_t>(dsp->getLatencySamples());
    require(std::equal(bypass.begin()+delay,bypass.end(),input.begin()),"Sensitivity affected latency-aligned bypass");

    set(*dsp,orderPhaseReferenceId,1.0f);
    set(*dsp,orderPhaseSlopeId,18.0f);
    set(*dsp,orderPhaseModSourceId,2.0f);
    set(*dsp,orderPhaseModDepthId,28.0f);
    set(*dsp,orderSensitivityCrestId,0.25f);
    juce::MemoryBlock saved;
    dsp->getStateInformation(saved);
    const auto restored = processor<double>(1);
    restored->setStateInformation(saved.getData(),static_cast<int>(saved.getSize()));
    for (const auto* id : {orderPhaseReferenceId,orderPhaseSlopeId,orderPhaseModSourceId,orderPhaseModDepthId,
                           orderDetectorModeId,orderSensitivityPeakId,orderSensitivityCrestId,orderSensitivityTiltId})
        require(restored->parameters.getRawParameterValue(id)->load() == dsp->parameters.getRawParameterValue(id)->load(),
                "New phase or sensitivity settings did not survive a host state roundtrip");

    const auto oldState = juce::ValueTree(dsp->parameters.state.getType());
    dsp->restoreParameterState(oldState);
    require(dsp->parameters.getRawParameterValue(orderDetectorModeId)->load() == 0.0f
            && std::abs(dsp->parameters.getRawParameterValue(orderSensitivityPeakId)->load()) < 1.0e-7f,
            "Older state retained detector settings from the preceding state");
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
    for (std::size_t k = 0; k < amplab::harmonicOrderCount; ++k)
        set(*dsp,amplab::harmonicOrderAmplitudeIds[k],0.22f);
    set(*dsp,amplab::orderPhaseReferenceId,1.0f);
    set(*dsp,amplab::orderPhaseSlopeId,11.0f);
    set(*dsp,amplab::orderPhaseModModeId,2.0f);
    set(*dsp,amplab::orderPhaseModSourceId,1.0f);
    set(*dsp,amplab::orderPhaseModDepthId,22.0f);
    set(*dsp,amplab::orderPhaseModTiltId,0.8f);
    set(*dsp,amplab::orderTransientPhaseId,18.0f);
    set(*dsp,amplab::orderDetectorModeId,3.0f);
    set(*dsp,amplab::orderSensitivityTargetId,2.0f);
    set(*dsp,amplab::orderSensitivityPeakId,0.6f);
    set(*dsp,amplab::orderSensitivityRmsId,0.5f);
    set(*dsp,amplab::orderSensitivityCrestId,0.4f);
    set(*dsp,amplab::orderSensitivityTiltId,0.6f);
    set(*dsp,amplab::orderSensitivityCurvatureId,0.2f);
    set(*dsp,amplab::orderSaturationTypeId,1.0f);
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
    Bench fixedTiming;
    const auto reset = run(*dsp,channels,input,block,false,&fixedTiming);
    require(first == reset,"Combined phase and sensitivity changed after reset or with block partition");
    set(*dsp,amplab::orderQualityId,1.0f);
    (void)run(*dsp,channels,input,block,true);
    require(dsp->getLatencySamples() == delay,"Changing oversampling changed PDC");
    std::cout << "Combined phase and sensitivity " << rate << " " << channels << "ch "
              << (std::is_same_v<Sample,double> ? "double" : "float")
              << " variable_rtf=" << timing.elapsed/duration << " variable_max_ms=" << 1000*timing.maximum
              << " fixed_rtf=" << fixedTiming.elapsed/duration << " fixed_max_ms=" << 1000*fixedTiming.maximum << '\n';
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
        testPhaseReference();
        testPeakRmsAndSensitivity();
        testDynamicPhase();
        testSensitivityProduct();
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
