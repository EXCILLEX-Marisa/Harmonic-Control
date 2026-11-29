#include "HarmonicTransferDisplay.h"
#include <cmath>

namespace harmonicui
{
HarmonicTransferDisplay::HarmonicTransferDisplay() { setOpaque(true); }
void HarmonicTransferDisplay::setProbe(const HarmonicProbeResult& probe)
{
    probe_ = probe;
    rebuildCurve();
    repaint();
}
void HarmonicTransferDisplay::setPending()
{
    probe_.valid = false;
    curvePath_.clear();
    repaint();
}
void HarmonicTransferDisplay::resized()
{
    const bool compact = getHeight() < 210;
    const int reserve = compact ? 64 : 112;
    const float side = static_cast<float>(std::max(1, std::min(getWidth() - (compact ? 36 : 64), getHeight() - reserve)));
    plotBounds_ = { (getWidth() - side) * 0.5f, (compact ? 28.0f : 57.0f) + (getHeight() - reserve - side) * 0.5f, side, side };
    rebuildCurve();
}
void HarmonicTransferDisplay::rebuildCurve()
{
    curvePath_.clear();
    axisExtent_ = 0.3f;
    if (!probe_.valid || plotBounds_.isEmpty()) return;
    for (std::size_t index = 0; index < probe_.xyInput.size(); ++index)
        axisExtent_ = std::max(axisExtent_, 1.1f * std::max(std::abs(probe_.xyInput[index]), std::abs(probe_.xyOutput[index])));
    const auto point = [&](std::size_t index)
    {
        return juce::Point<float> { plotBounds_.getCentreX() + probe_.xyInput[index] / axisExtent_ * plotBounds_.getWidth() * 0.5f,
                                   plotBounds_.getCentreY() - probe_.xyOutput[index] / axisExtent_ * plotBounds_.getHeight() * 0.5f };
    };
    curvePath_.startNewSubPath(point(0));
    for (std::size_t index = 1; index < probe_.xyInput.size(); ++index) curvePath_.lineTo(point(index));
    curvePath_.closeSubPath();
}
void HarmonicTransferDisplay::paint(juce::Graphics& g)
{
    const bool compact = getHeight() < 210;
    g.fillAll(limiterui::theme::plotBg);
    g.setColour(limiterui::theme::border);
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);
    g.setColour(limiterui::theme::muted);
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText(compact ? "PROBE LOOP" : "INPUT / OUTPUT PROBE LOOP", 12, 6, getWidth() - 24, 16, juce::Justification::left);
    g.setFont(juce::FontOptions(9.0f));
    if (!compact)
        g.drawText("1 kHz | 0.25 peak | normal output", 12, 25, getWidth() - 24, 14, juce::Justification::left);
    if (plotBounds_.isEmpty()) return;
    const float cx = plotBounds_.getCentreX(), cy = plotBounds_.getCentreY();
    const float half = plotBounds_.getWidth() * 0.5f;
    g.setColour(limiterui::theme::grid);
    for (const float fraction : { -0.5f, 0.5f })
    {
        g.drawHorizontalLine(static_cast<int>(cy + fraction * half), plotBounds_.getX(), plotBounds_.getRight());
        g.drawVerticalLine(static_cast<int>(cx + fraction * half), plotBounds_.getY(), plotBounds_.getBottom());
    }
    g.setColour(limiterui::theme::borderLight);
    g.drawHorizontalLine(static_cast<int>(cy), plotBounds_.getX(), plotBounds_.getRight());
    g.drawVerticalLine(static_cast<int>(cx), plotBounds_.getY(), plotBounds_.getBottom());
    g.setColour(limiterui::theme::inputLine);
    g.drawLine(plotBounds_.getX(), plotBounds_.getBottom(), plotBounds_.getRight(), plotBounds_.getY(), 1.0f);
    g.setFont(juce::FontOptions(8.0f));
    g.setColour(limiterui::theme::muted);
    if (!compact)
    {
        g.drawText("+" + juce::String(axisExtent_, 2), 1, static_cast<int>(plotBounds_.getY()) - 5, 29, 10, juce::Justification::right);
        g.drawText("-" + juce::String(axisExtent_, 2), 1, static_cast<int>(plotBounds_.getBottom()) - 5, 29, 10, juce::Justification::right);
        g.drawText("-" + juce::String(axisExtent_, 2), static_cast<int>(plotBounds_.getX()), static_cast<int>(plotBounds_.getBottom()) + 3, 40, 10, juce::Justification::left);
        g.drawText("+" + juce::String(axisExtent_, 2), static_cast<int>(plotBounds_.getRight()) - 40, static_cast<int>(plotBounds_.getBottom()) + 3, 40, 10, juce::Justification::right);
    }
    if (probe_.valid)
    {
        const juce::Graphics::ScopedSaveState save(g);
        g.reduceClipRegion(plotBounds_.toNearestInt());
        g.setColour(limiterui::theme::accent);
        g.strokePath(curvePath_, juce::PathStrokeType(2.0f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }
    else
    {
        g.setColour(limiterui::theme::muted);
        g.drawText("Measuring...", plotBounds_.toNearestInt(), juce::Justification::centred);
    }
    g.setColour(limiterui::theme::muted);
    g.setFont(juce::FontOptions(8.5f));
    g.drawText((compact ? "1k; 0.25 pk; PDC " : "X input / Y output (FS); PDC ") + juce::String(probe_.latencySamples),
               12, getHeight() - 29, getWidth() - 24, 12, juce::Justification::left);
    g.drawText(compact ? "FS; state + filters" : "Includes state and filters; fixed probe", 12, getHeight() - 16,
               getWidth() - 24, 12, juce::Justification::left);
}
} // namespace harmonicui
