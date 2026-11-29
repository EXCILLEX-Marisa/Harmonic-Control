#include "Typography.h"
#include <LimiterFonts.h>
#include "design/DesignTokens.h"
namespace limiterui::type
{
juce::Typeface::Ptr face(bool strong)
{
    // UI-only typeface creation. The original licensed font is embedded.
    static const auto regular = juce::Typeface::createSystemTypefaceFor(
        LimiterFonts::InterRegular_otf, LimiterFonts::InterRegular_otfSize);
    static const auto semibold = juce::Typeface::createSystemTypefaceFor(
        LimiterFonts::InterSemiBold_otf, LimiterFonts::InterSemiBold_otfSize);
    return strong ? semibold : regular;
}
juce::Font text(float height, bool strong)
{
    return juce::Font(juce::FontOptions(face(strong)).withHeight(height)
        .withFallbacks({"Microsoft YaHei", "Noto Sans CJK SC", "Segoe UI"}));
}
juce::Font number(float height, bool strong)
{
    return juce::Font(juce::FontOptions(face(strong)).withHeight(height)
        .withFallbacks({"Microsoft YaHei", "Noto Sans CJK SC", "Segoe UI"})
        .withFeatureEnabled(juce::FontFeatureTag{"tnum"}));
}
juce::Font forRole(Role role)
{
    using namespace design::type_size;
    switch (role)
    {
        case Role::Title: return text(title);
        case Role::Section: return text(section, true);
        case Role::Label: return text(label);
        case Role::Value: return number(value);
        case Role::Small: return text(small);
        case Role::Body: return text(body);
    }
    return text(body);
}
}
