#pragma once

#include <array>

namespace harmonicui
{
enum class SignalModule
{
    input, dynamics, memory, harmonics, interaction, saturation, subharmonics, topology, output
};

enum SignalCapability : unsigned
{
    orderAmplitude = 1u<<0, orderPhase = 1u<<1, memoryState = 1u<<2, pathDependent = 1u<<3,
    subharmonics = 1u<<4, intermodulation = 1u<<5, feedback = 1u<<6, stateCoupling = 1u<<7,
    stereoLinked = 1u<<8, independentChannels = 1u<<9, wideRate = 1u<<10, latency = 1u<<11
};

struct SignalModuleInfo
{
    const char* title;
    const char* placement;
    unsigned capabilities;
};

inline constexpr std::array<SignalModuleInfo,9> signalModules {{
    {"Input", "Input gain and frequency shaping before detection and harmonic generation.", independentChannels},
    {"Dynamics", "Attack, release, bias and Sag before the memory stage.", memoryState|stereoLinked|independentChannels},
    {"Memory", "Per-channel history before the main harmonic route or the aligned parallel return.", memoryState|pathDependent|independentChannels},
    {"Harmonics", "H1-H10 gain, phase and individual filters before the wet sum.", orderAmplitude|orderPhase|wideRate|latency|independentChannels},
    {"Interaction", "Cross-band products enter the main wet sum before saturation.", intermodulation|wideRate|independentChannels},
    {"Saturation", "Main wet waveshaper. The terminal clipper follows when Order Shaping is on.", wideRate|independentChannels},
    {"Subharmonics", "An input-driven branch joins the wet signal after reconstruction.", subharmonics|memoryState|independentChannels},
    {"Topology", "Aligned routing and explicit state connections between the signal stages.", feedback|stateCoupling|memoryState|latency},
    {"Output", "Wet compensation and EQ, dry/wet balance, output gain and final peak protection.", stereoLinked|latency}
}};
} // namespace harmonicui
