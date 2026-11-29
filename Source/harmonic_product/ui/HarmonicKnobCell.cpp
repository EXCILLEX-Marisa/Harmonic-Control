#include "HarmonicKnobCell.h"

namespace harmonicui
{
namespace
{
constexpr float kKnobStart = juce::MathConstants<float>::pi * 0.75f;
constexpr float kKnobEnd = juce::MathConstants<float>::pi * 2.25f;
} // namespace

HarmonicKnobCell::HarmonicKnobCell(juce::AudioProcessorValueTreeState& state,
                                   const juce::String& parameterId,
                                   const juce::String& displayName,
                                   const juce::String& suffix,
                                   bool bipolar,
                                   int decimals,
                                   bool compact)
    : parameterId_(parameterId),
      compact_(compact),
      attachment_(state, parameterId, slider)
{
    setComponentID(parameterId);
    slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    slider.setRotaryParameters(static_cast<double>(kKnobStart),
                               static_cast<double>(kKnobEnd), true);
    slider.setTextValueSuffix(suffix);
    slider.setNumDecimalPlacesToDisplay(decimals);
    slider.setMouseDragSensitivity(160);
    slider.setScrollWheelEnabled(true);

    if (auto* param = state.getParameter(parameterId))
        slider.setDoubleClickReturnValue(true, param->convertFrom0to1(param->getDefaultValue()));

    if (bipolar)
        slider.getProperties().set("bipolar", 1);

    if (auto* parameter = state.getParameter(parameterId))
        slider.setTooltip(displayName + ": " + parameter->getText(0.0f, 32) + " to "
            + parameter->getText(1.0f, 32) + "; double-click resets to "
            + parameter->getText(parameter->getDefaultValue(), 32));
    addAndMakeVisible(slider);

    value.setJustificationType(juce::Justification::centred);
    value.setColour(juce::Label::textColourId, limiterui::theme::text);
    value.setFont(juce::FontOptions(compact ? 9.0f : 12.0f, juce::Font::bold));
    value.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(value);

    name.setText(displayName, juce::dontSendNotification);
    name.setJustificationType(juce::Justification::centred);
    name.setColour(juce::Label::textColourId, limiterui::theme::muted);
    name.setFont(juce::FontOptions(compact ? 8.0f : 10.0f));
    name.setInterceptsMouseClicks(false, false);
    addAndMakeVisible(name);
}

void HarmonicKnobCell::resized()
{
    if (compact_)
    {
        constexpr int dial = 44;
        slider.setBounds((getWidth() - dial) / 2, 0, dial, dial);
        value.setBounds(0, dial + 4, getWidth(), 13);
        name.setBounds(0, dial + 19, getWidth(), 12);
    }
    else
    {
        const int dial = std::clamp(getHeight() - 64, 34, 64);
        const int top = getHeight() < 130 ? 4 : 18;
        slider.setBounds((getWidth() - dial) / 2, top, dial, dial);
        value.setBounds(0, top + dial + 6, getWidth(), 16);
        name.setBounds(0, top + dial + 24, getWidth(), 14);
    }
}

void HarmonicKnobCell::refresh()
{
    const auto isEnabled = slider.isEnabled();
    const auto currentValue = slider.getValue();

    if (isEnabled != lastEnabled_)
    {
        lastEnabled_ = isEnabled;
        value.setAlpha(isEnabled ? 1.0f : 0.45f);
        name.setAlpha(isEnabled ? 1.0f : 0.45f);
    }

    if (std::abs(currentValue - lastValue_) > 1.0e-5)
    {
        lastValue_ = currentValue;
        value.setText(slider.getTextFromValue(currentValue),
                      juce::dontSendNotification);
    }
}

GroupPanel::GroupPanel(juce::String titleText)
    : title(std::move(titleText))
{
}

void GroupPanel::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.setColour(limiterui::theme::panelRaised);
    g.fillRoundedRectangle(bounds, 8.0f);
    g.setColour(limiterui::theme::border);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 8.0f, 1.0f);

    g.setColour(limiterui::theme::accent);
    g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
    g.drawText(title, getLocalBounds().removeFromTop(20)
                           .withTrimmedLeft(10).withTrimmedRight(6),
               juce::Justification::centredLeft);
}
} // namespace harmonicui
