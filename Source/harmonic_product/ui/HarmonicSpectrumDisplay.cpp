#include "HarmonicSpectrumDisplay.h"
#include <cmath>

namespace harmonicui
{
HarmonicSpectrumDisplay::HarmonicSpectrumDisplay() { setOpaque(true); }
void HarmonicSpectrumDisplay::setProbe(const HarmonicProbeResult& probe)
{
    probe_ = probe;
    repaint();
}
void HarmonicSpectrumDisplay::setPending()
{
    probe_.valid = false;
    repaint();
}
void HarmonicSpectrumDisplay::paint(juce::Graphics& g)
{
    g.fillAll(limiterui::theme::plotBg);
    g.setColour(limiterui::theme::border);
    g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(0.5f), 6.0f, 1.0f);
    constexpr int pad = 12;
    const int width = getWidth(), height = getHeight();
    g.setColour(limiterui::theme::muted);
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText("HARMONICS  /  OFFLINE PRODUCT PROBE", pad, 6, width - 2 * pad, 16, juce::Justification::left);
    g.setFont(juce::FontOptions(9.0f));
    g.drawText("1 kHz | 0.25 peak | 48 kHz | output | 2 s preroll + 0.1 s",
               pad, 24, width - 2 * pad, 14, juce::Justification::left);
    if (!probe_.valid)
    {
        g.setColour(limiterui::theme::muted);
        g.drawText("Measuring fixed probe...", pad, 48, width - 2 * pad, std::max(16, height - 60), juce::Justification::centred);
        return;
    }
    const bool showStats = width >= 460;
    const float statsWidth = showStats ? 180.0f : 0.0f;
    const float sepX = static_cast<float>(width) - statsWidth - pad;
    const float plotX0 = pad + 34.0f, plotX1 = sepX - 12.0f;
    const float topY = 76.0f, bottomY = static_cast<float>(height) - 34.0f;
    const float spanY = std::max(1.0f, bottomY - topY);
    if (plotX1 <= plotX0 || bottomY <= topY) return;
    g.setColour(limiterui::theme::muted);
    g.setFont(juce::FontOptions(8.0f));
    g.drawText("dBFS", pad, 49, 34, 12, juce::Justification::left);
    // Grid labels live outside the bars, and values occupy a separate row.
    for (const int db : { 0, -30, -60, -90, -120 })
    {
        if (spanY < 70.0f && db != 0 && db != -120) continue;
        if (spanY >= 70.0f && spanY < 100.0f && (db == -30 || db == -90)) continue;
        const float y = bottomY - barHeightFraction(static_cast<float>(db)) * spanY;
        g.setColour(limiterui::theme::grid);
        g.drawHorizontalLine(static_cast<int>(y), plotX0, plotX1);
        g.setColour(limiterui::theme::muted);
        g.drawText(juce::String(db), pad, static_cast<int>(y - 5), 28, 10, juce::Justification::right);
    }
    constexpr float gap = 6.0f;
    const auto bars = static_cast<std::size_t>(probe_.harmonicCount-1);
    const float barWidth = (plotX1 - plotX0 - static_cast<float>(bars-1)*gap)/static_cast<float>(bars);
    for (std::size_t index = 0; index < bars; ++index)
    {
        const bool even = index % 2 == 0;
        const auto colour = even ? limiterui::theme::accent : limiterui::theme::warn;
        const float x = plotX0 + static_cast<float>(index) * (barWidth + gap);
        const float db = probe_.harmonicDbfs[index];
        const float barHeight = barHeightFraction(db) * spanY;
        if (barHeight > 0.0f)
        {
            g.setColour(colour.withAlpha(0.3f));
            g.fillRect(x, bottomY - barHeight, barWidth, barHeight);
            g.setColour(colour);
            g.fillRect(x, bottomY - barHeight, barWidth, std::min(2.0f, barHeight));
        }
        g.setColour(limiterui::theme::text);
        g.setFont(juce::FontOptions(8.0f));
        g.drawText(db <= -120.0f ? "<-120" : juce::String(db, 1),
                   static_cast<int>(x - 2), 51, static_cast<int>(barWidth + 4), 14, juce::Justification::centred);
        g.setColour(colour);
        g.setFont(juce::FontOptions(9.0f, juce::Font::bold));
        g.drawText("H" + juce::String(static_cast<int>(index + 2)), static_cast<int>(x),
                   static_cast<int>(bottomY + 6), static_cast<int>(barWidth), 12, juce::Justification::centred);
    }
    if (!showStats) return;
    g.setColour(limiterui::theme::border);
    g.drawVerticalLine(static_cast<int>(sepX), 48.0f, static_cast<float>(height - pad));
    const int statsX = static_cast<int>(sepX) + pad;
    const int statsW = width - pad - statsX;
    int y = 48;
    const auto stat = [&](const juce::String& key, const juce::String& value, juce::Colour colour)
    {
        if (y + 30 > height - pad) return;
        g.setFont(juce::FontOptions(8.5f));
        g.setColour(limiterui::theme::muted);
        g.drawText(key, statsX, y, statsW, 13, juce::Justification::left);
        g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
        g.setColour(colour);
        g.drawText(value, statsX, y + 14, statsW, 15, juce::Justification::left);
        y += 40;
    };
    stat("THD  (H2-H" + juce::String(probe_.harmonicCount) + " / H1)",
         probe_.thdAvailable ? juce::String(probe_.thdPercent, 3) + "%" : juce::String("—"), limiterui::theme::accent);
    const bool aboveFloor = probe_.evenRatio + probe_.oddRatio > 0.0f;
    stat("EVEN HARMONIC ENERGY", aboveFloor ? juce::String(probe_.evenRatio * 100.0f, 1) + "%" : "Below probe floor", limiterui::theme::accent);
    stat("ODD HARMONIC ENERGY", aboveFloor ? juce::String(probe_.oddRatio * 100.0f, 1) + "%" : "Below probe floor", limiterui::theme::warn);
    stat("ACTIVE ENGINE", probe_.modeIndex == 1 ? "RMS COLOR" : "HARMONIC CONTROL", limiterui::theme::text);
    stat("SINE LEVEL CONVENTION", "dBFS peak amplitude", limiterui::theme::muted);
}
} // namespace harmonicui
