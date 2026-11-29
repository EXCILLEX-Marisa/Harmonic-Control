#include "HarmonicMeterRail.h"

namespace harmonicui
{
namespace
{
constexpr float kStatusBlockHeight = 84.0f;
constexpr float kMeterFloorDb = -48.0f;
} // namespace

HarmonicMeterRail::HarmonicMeterRail()
{
    setOpaque(true);
}

void HarmonicMeterRail::update(const State& state)
{
    const auto now = juce::Time::getMillisecondCounter();
    const float dt = lastUpdateTimeMs_ == 0
        ? 0.016f
        : juce::jlimit(0.001f, 0.1f, static_cast<float>(now - lastUpdateTimeMs_) * 0.001f);
    lastUpdateTimeMs_ = now;

    auto smoothPeak = [dt](float& current, float target, float decayRate)
    {
        if (target >= current)
            current = target;
        else
            current = juce::jmax(target, current - decayRate * dt);
    };

    smoothPeak(displayInDb_, state.inDb, 6.0f);
    smoothPeak(displayOutDb_, state.outDb, 6.0f);

    const auto hold = [now, dt](float level, float& peak, juce::uint32& until)
    {
        if (level >= peak) { peak = level; until = now + 1500; }
        else if (static_cast<juce::int32>(now - until) >= 0)
            peak = std::max(level, peak - 6.0f * dt);
    };
    hold(state.inDb, inputHoldDb_, inputHoldUntil_);
    hold(state.outDb, outputHoldDb_, outputHoldUntil_);

    state_ = state;
    state_.inHoldDb = inputHoldDb_;
    state_.outHoldDb = outputHoldDb_;
    repaint();
}

void HarmonicMeterRail::drawMeter(juce::Graphics& g, juce::Rectangle<float> bounds,
                                  float levelDb, float holdDb)
{
    g.setColour(limiterui::theme::plotBg);
    g.fillRoundedRectangle(bounds, 2.5f);
    g.setColour(limiterui::theme::border);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 2.5f, 1.0f);

    const float frac = juce::jlimit(0.0f, 1.0f, (levelDb - kMeterFloorDb) / (-kMeterFloorDb));
    const float fillH = bounds.getHeight() * frac;
    if (fillH > 1.0f)
    {
        const auto fillRect = bounds.withTop(bounds.getBottom() - fillH);
        g.setColour(limiterui::theme::accentDim);
        g.fillRoundedRectangle(fillRect, 2.0f);
        g.setColour(limiterui::theme::accent);
        g.fillRect(fillRect.getX(), fillRect.getY(), fillRect.getWidth(), 2.0f);
    }

    const float holdFrac = juce::jlimit(0.0f, 1.0f, (holdDb - kMeterFloorDb) / (-kMeterFloorDb));
    if (holdFrac > 0.01f)
    {
        const float hy = bounds.getBottom() - bounds.getHeight() * holdFrac;
        g.setColour(limiterui::theme::text);
        g.drawHorizontalLine(static_cast<int>(hy), bounds.getX(), bounds.getRight());
    }
}

void HarmonicMeterRail::paint(juce::Graphics& g)
{
    const auto bounds = getLocalBounds().toFloat();
    g.fillAll(limiterui::theme::window);
    g.setColour(limiterui::theme::panel);
    g.fillRoundedRectangle(bounds, 8.0f);
    g.setColour(limiterui::theme::border);
    g.drawRoundedRectangle(bounds.reduced(0.5f), 8.0f, 1.0f);

    constexpr float pad = 10.0f;
    const float statusTop = bounds.getBottom() - kStatusBlockHeight - pad;
    const float meterBottom = statusTop - 18.0f;
    const float top = pad + 18.0f;

    const float barWidth = 28.0f;
    const float gapX = (bounds.getWidth() - 2.0f * pad - 2.0f * barWidth);
    const float xIn = pad + 4.0f;
    const float xOut = xIn + barWidth + gapX - 8.0f;

    // IN Meter
    const auto inBounds = juce::Rectangle<float>(xIn, top, barWidth, meterBottom - top);
    drawMeter(g, inBounds, displayInDb_, state_.inHoldDb);
    g.setColour(limiterui::theme::text);
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText(state_.inDb > -80.0f ? juce::String(state_.inDb, 1) : "-inf",
               static_cast<int>(xIn - 6.0f), static_cast<int>(pad), static_cast<int>(barWidth + 12.0f), 14,
               juce::Justification::centred);
    g.setColour(limiterui::theme::muted);
    g.setFont(juce::FontOptions(9.0f));
    g.drawText("IN", static_cast<int>(xIn - 6.0f), static_cast<int>(meterBottom + 2.0f),
               static_cast<int>(barWidth + 12.0f), 12, juce::Justification::centred);

    // OUT Meter
    const auto outBounds = juce::Rectangle<float>(xOut, top, barWidth, meterBottom - top);
    drawMeter(g, outBounds, displayOutDb_, state_.outHoldDb);
    g.setColour(limiterui::theme::text);
    g.setFont(juce::FontOptions(10.5f, juce::Font::bold));
    g.drawText(state_.outDb > -80.0f ? juce::String(state_.outDb, 1) : "-inf",
               static_cast<int>(xOut - 6.0f), static_cast<int>(pad), static_cast<int>(barWidth + 12.0f), 14,
               juce::Justification::centred);
    g.setColour(limiterui::theme::muted);
    g.setFont(juce::FontOptions(9.0f));
    g.drawText("OUT", static_cast<int>(xOut - 6.0f), static_cast<int>(meterBottom + 2.0f),
               static_cast<int>(barWidth + 12.0f), 12, juce::Justification::centred);

    // Overload indicator
    if (state_.outDb >= -0.1f)
    {
        g.setColour(limiterui::theme::danger);
        g.fillEllipse(xOut + barWidth - 4.0f, pad + 2.0f, 5.0f, 5.0f);
    }

    // Status divider
    g.setColour(limiterui::theme::border);
    g.drawHorizontalLine(static_cast<int>(statusTop - 6.0f), pad, bounds.getRight() - pad);

    // Status box
    const char* kRouteNames[] = { "SAT", "PURE H2", "PURE H3", "BASS", "DETAIL", "RMS", "H1–H10" };
    const auto rName = (state_.routeIndex >= 0 && state_.routeIndex < 7) ? kRouteNames[state_.routeIndex] : "SAT";

    const struct Row { const char* key; juce::String val; juce::Colour col; } rows[4] = {
        { "ROUTE", rName, limiterui::theme::text },
        { "PDC", juce::String(state_.latencySamples), limiterui::theme::text },
        { "OS", juce::String(state_.oversamplingFactor) + "x " + (state_.isLinearPhase ? "FIR" : "IIR"), limiterui::theme::text },
        { "GUARD", state_.guardActive ? "ACTIVE" : "IDLE", state_.guardActive ? limiterui::theme::warn : limiterui::theme::muted }
    };

    float sy = statusTop;
    g.setFont(juce::FontOptions(9.0f));
    for (const auto& r : rows)
    {
        g.setColour(limiterui::theme::muted);
        g.drawText(r.key, static_cast<int>(pad + 2.0f), static_cast<int>(sy), 48, 14, juce::Justification::left);
        g.setColour(r.col);
        g.drawText(r.val, static_cast<int>(pad + 48.0f), static_cast<int>(sy), static_cast<int>(bounds.getWidth() - 2.0f * pad - 50.0f), 14, juce::Justification::right);
        sy += 16.5f;
    }
}
} // namespace harmonicui
