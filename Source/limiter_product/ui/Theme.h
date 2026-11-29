#pragma once
#include <JuceHeader.h>
#include "design/DesignTokens.h"

namespace limiterui::theme
{
enum class Skin { Graphite = 0, Porcelain = 1 };
struct Palette
{
    juce::Colour window, panel, panelRaised, border, borderLight, grid;
    juce::Colour accent, accentGlow, accentDim, text, muted, quiet, warn, danger, disabled;
    juce::Colour knobTrack, knobFace, knobFaceHighlight, plotBg, inputLine;
    juce::Colour meterNormal, meterWarm, meterHot;
    juce::Colour knobPointer, reduction, reductionFill, upward;
    juce::Colour lf,lfInk;
};
inline const Palette graphite {
    juce::Colour{design::graphite::window},
    juce::Colour{design::graphite::panel},
    juce::Colour{design::graphite::panelRaised},
    juce::Colour{design::graphite::border},
    juce::Colour{design::graphite::borderLight},
    juce::Colour{design::graphite::grid},
    juce::Colour{design::graphite::accent},
    juce::Colour{design::graphite::accentGlow},
    juce::Colour{design::graphite::accentDim},
    juce::Colour{design::graphite::text},
    juce::Colour{design::graphite::muted},
    juce::Colour{design::graphite::quiet},
    juce::Colour{design::graphite::warn},
    juce::Colour{design::graphite::danger},
    juce::Colour{design::graphite::disabled},
    juce::Colour{design::graphite::knobTrack},
    juce::Colour{design::graphite::knobFace},
    juce::Colour{design::graphite::knobFaceHighlight},
    juce::Colour{design::graphite::plotBg},
    juce::Colour{design::graphite::inputLine},
    juce::Colour{design::graphite::meterNormal},
    juce::Colour{design::graphite::meterWarm},
    juce::Colour{design::graphite::meterHot},
    juce::Colour{design::graphite::knobPointer},
    juce::Colour{design::graphite::reduction},
    juce::Colour{design::graphite::reductionFill},
    juce::Colour{design::graphite::upward},
    juce::Colour{0xff00a1a7u},juce::Colour{0xff00a1a7u}
};
inline const Palette porcelain {
    juce::Colour{design::porcelain::window},
    juce::Colour{design::porcelain::panel},
    juce::Colour{design::porcelain::panelRaised},
    juce::Colour{design::porcelain::border},
    juce::Colour{design::porcelain::borderLight},
    juce::Colour{design::porcelain::grid},
    juce::Colour{design::porcelain::accent},
    juce::Colour{design::porcelain::accentGlow},
    juce::Colour{design::porcelain::accentDim},
    juce::Colour{design::porcelain::text},
    juce::Colour{design::porcelain::muted},
    juce::Colour{design::porcelain::quiet},
    juce::Colour{design::porcelain::warn},
    juce::Colour{design::porcelain::danger},
    juce::Colour{design::porcelain::disabled},
    juce::Colour{design::porcelain::knobTrack},
    juce::Colour{design::porcelain::knobFace},
    juce::Colour{design::porcelain::knobFaceHighlight},
    juce::Colour{design::porcelain::plotBg},
    juce::Colour{design::porcelain::inputLine},
    juce::Colour{design::porcelain::meterNormal},
    juce::Colour{design::porcelain::meterWarm},
    juce::Colour{design::porcelain::meterHot},
    juce::Colour{design::porcelain::knobPointer},
    juce::Colour{design::porcelain::reduction},
    juce::Colour{design::porcelain::reductionFill},
    juce::Colour{design::porcelain::upward},
    juce::Colour{0xff00a1a7u},juce::Colour{0xff00a1a7u}
};
inline const Palette& forSkin(Skin skin) noexcept { return skin==Skin::Porcelain ? porcelain : graphite; }
class Provider
{
public:
    virtual ~Provider() = default;
    virtual const Palette& palette() const noexcept = 0;
};
inline const Palette& forComponent(const juce::Component& c) noexcept
{
    if(auto* p=dynamic_cast<const Provider*>(&c.getLookAndFeel())) return p->palette();
    return graphite;
}
// Immutable default aliases for standalone fixtures, never mutable global state.
inline const auto window=graphite.window, panel=graphite.panel, panelRaised=graphite.panelRaised;
inline const auto border=graphite.border, borderLight=graphite.borderLight, grid=graphite.grid;
inline const auto accent=graphite.accent, accentGlow=graphite.accentGlow, accentDim=graphite.accentDim;
inline const auto text=graphite.text, muted=graphite.muted, warn=graphite.warn, danger=graphite.danger;
inline const auto knobTrack=graphite.knobTrack, knobFace=graphite.knobFace, knobFaceHighlight=graphite.knobFaceHighlight;
inline const auto plotBg=graphite.plotBg, inputLine=graphite.inputLine;
inline const auto meterNormal=graphite.meterNormal, meterWarm=graphite.meterWarm, meterHot=graphite.meterHot;
}
