#pragma once

#include <JuceHeader.h>
#include "Theme.h"

namespace limiterui
{
// Round144 规格 §4 / Round145 W2：limiter 产品专用 LookAndFeel。
// 双弧旋钮（单极自最小值端累积，双极自 12 点位向两侧）、LED 开关、
// 统一 ComboBox 与按钮。所有视觉取自 theme token，自有实现。
class LimiterLookAndFeel final : public juce::LookAndFeel_V4, public theme::Provider
{
public:
    LimiterLookAndFeel();
    std::unique_ptr<juce::FocusOutline> createFocusOutlineForComponent(juce::Component&) override {return {};}
    juce::Rectangle<int> getTooltipBounds(const juce::String&,juce::Point<int>,juce::Rectangle<int>) override;
    void drawTooltip(juce::Graphics&,const juce::String&,int,int) override;
    void setSkin(theme::Skin);
    theme::Skin skin() const noexcept { return skin_; }
    const theme::Palette& palette() const noexcept override { return theme::forSkin(skin_); }
    int getSliderThumbRadius(juce::Slider& slider) override
    {
        if(bool(slider.getProperties().getWithDefault("graphInput",false))) return bool(slider.getProperties().getWithDefault("ceilingRail",false))?8:18;
        return juce::LookAndFeel_V4::getSliderThumbRadius(slider);
    }

    void drawRotarySlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPos, float rotaryStartAngle,
                          float rotaryEndAngle, juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int width, int height,
                          float sliderPos, float minSliderPos, float maxSliderPos,
                          juce::Slider::SliderStyle, juce::Slider&) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&,
                          bool shouldDrawButtonAsHighlighted,
                          bool shouldDrawButtonAsDown) override;
    void drawComboBox(juce::Graphics&, int width, int height, bool isButtonDown,
                      int arrowX, int arrowY, int arrowW, int arrowH,
                      juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override;
    juce::Font getPopupMenuFont() override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&,
                              const juce::Colour& backgroundColour,
                              bool shouldDrawButtonAsHighlighted,
                              bool shouldDrawButtonAsDown) override;
private:
    void drawButtonText(juce::Graphics&,juce::TextButton&,bool,bool) override;
    theme::Skin skin_ { theme::Skin::Graphite };
};
} // namespace limiterui
