#pragma once
#include <JuceHeader.h>

namespace limiterui::type
{
juce::Typeface::Ptr face(bool strong);
juce::Font text(float height, bool strong = false);
juce::Font number(float height, bool strong = true);
enum class Role { Title, Section, Label, Value, Body, Small };
juce::Font forRole(Role);
}
