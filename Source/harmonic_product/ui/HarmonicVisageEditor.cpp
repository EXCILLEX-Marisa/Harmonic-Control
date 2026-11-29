#include "../HarmonicControlEditor.h"

#include <juce_gui_basics/native/juce_ScopedThreadDPIAwarenessSetter_windows.h>

#include <utility>

namespace
{
using harmonicui::VisageAction;
using harmonicui::VisageControl;
using harmonicui::VisageInput;
using harmonicui::VisagePanel;
using harmonicui::VisageStatus;
using Style = VisageControl::Style;
using Area = VisageControl::Area;

juce::File preferenceFile()
{
    return juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
        .getChildFile("Miawy Research").getChildFile("Harmonic Control").getChildFile("interface.xml");
}

juce::PopupMenu::Options menuOptions(const VisageInput& input, juce::Component& owner)
{
    const auto at = juce::Desktop::getInstance().getDisplays().physicalToLogical(
        juce::Point<int>{input.screenX, input.screenY});
    return juce::PopupMenu::Options().withTargetComponent(&owner)
        .withTargetScreenArea({at.x, at.y, 1, 1});
}

void logRenderer(const juce::String& status)
{
    juce::Logger::writeToLog("Harmonic Control renderer: " + status);
    const auto log = juce::SystemStats::getEnvironmentVariable("HC_RENDERER_LOG", {});
    if (log.isNotEmpty() && juce::File::isAbsolutePath(log))
        juce::File(log).appendText(status + "\n");
}

void writeParameter(juce::RangedAudioParameter& parameter, float value)
{
    const float snapped = parameter.convertTo0to1(parameter.convertFrom0to1(juce::jlimit(0.0f, 1.0f, value)));
    if (parameter.getValue() != snapped)
        parameter.setValueNotifyingHost(snapped);
}

void setImmediately(juce::RangedAudioParameter& parameter, float value)
{
    const float snapped = parameter.convertTo0to1(parameter.convertFrom0to1(juce::jlimit(0.0f, 1.0f, value)));
    if (parameter.getValue() == snapped)
        return;
    parameter.beginChangeGesture();
    parameter.setValueNotifyingHost(snapped);
    parameter.endChangeGesture();
}

bool isResizeHandle(juce::Component* child)
{
    return dynamic_cast<juce::ResizableCornerComponent*>(child) != nullptr
        || dynamic_cast<juce::ResizableBorderComponent*>(child) != nullptr;
}
}

void HarmonicControlEditor::initialiseVisagePreferences()
{
    if (auto settings = juce::XmlDocument::parse(preferenceFile()))
    {
        visageRequested_ = settings->getBoolAttribute("visage", true);
        visageDark_ = settings->getBoolAttribute("dark", false);
    }
    const auto overrideRenderer = juce::SystemStats::getEnvironmentVariable("HC_RENDERER", {});
    if (overrideRenderer.equalsIgnoreCase("juce")) visageRequested_ = false;
    if (overrideRenderer.equalsIgnoreCase("visage")) visageRequested_ = true;
}

void HarmonicControlEditor::saveVisagePreferences() const
{
    const auto file = preferenceFile();
    if (file.getParentDirectory().createDirectory().wasOk())
    {
        juce::XmlElement xml("interface");
        xml.setAttribute("visage", visageRequested_);
        xml.setAttribute("dark", visageDark_);
        xml.writeTo(file);
    }
}

void HarmonicControlEditor::setVisageRequested(bool requested)
{
    visageRequested_ = requested;
    saveVisagePreferences();
    detachVisage();
    visageFailed_ = false;
    visageDiagnostic_ = requested ? juce::String{} : juce::String{"JUCE selected"};
    if (!requested) logRenderer(visageDiagnostic_);
    updateVisage();
}

void HarmonicControlEditor::endVisageGesture()
{
    if (auto* parameter = std::exchange(visageGesture_, nullptr))
        parameter->endChangeGesture();
}

void HarmonicControlEditor::detachVisage()
{
    endVisageGesture();
    if (visage_)
        visage_->endGesture();
    visage_.reset();
    visagePeer_ = nullptr;
    if (std::exchange(visageIsActive_, false))
        for (auto* child : getChildren())
            if (!isResizeHandle(child))
                child->setAlpha(1.0f);
}

void HarmonicControlEditor::updateVisage()
{
    auto* peer = getPeer();
    if (!visageRequested_ || !isShowing() || peer == nullptr)
    {
        if (visage_) detachVisage();
        return;
    }
    if (visageFailed_)
        return;
    auto* native = peer->getNativeHandle();
    if (native == nullptr)
        return;
    if (visage_ && visagePeer_ != native)
        detachVisage();

    const auto fail = [this](const juce::String& reason)
    {
        visageDiagnostic_ = "JUCE fallback: " + reason;
        visageFailed_ = true;
        logRenderer(visageDiagnostic_);
        detachVisage();
    };

    auto area = getLocalBounds();
    area.removeFromBottom(13); // Native child leaves the host's resize grip reachable.
    const auto scale = static_cast<float>(peer->getPlatformScaleFactor());
    const auto bounds = (peer->getComponent().getLocalArea(this, area).toFloat() * scale).toNearestInt();
    if (bounds.isEmpty())
        return;
    const juce::ScopedThreadDPIAwarenessSetter dpiScope(native);
    if (!visage_)
    {
        visage_ = std::make_unique<harmonicui::HarmonicVisage>([this](VisageInput input)
        {
            if (input.action != VisageAction::click)
            {
                handleVisageInput(std::move(input));
                return;
            }
            juce::MessageManager::callAsync(
                [safe = juce::Component::SafePointer<HarmonicControlEditor>(this), input = std::move(input)]() mutable
                {
                    if (safe != nullptr && safe->visage_)
                        safe->handleVisageInput(std::move(input));
                });
        });
        visagePeer_ = native;
        visage_->update(makeVisagePanel());
        if (!visage_->attach(native, bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(), scale))
        {
            fail("Direct3D window setup failed");
            return;
        }
        visageOpenedAt_ = juce::Time::getMillisecondCounter();
    }
    else
    {
        visage_->setBounds(bounds.getX(), bounds.getY(), bounds.getWidth(), bounds.getHeight(), scale);
        visage_->update(makeVisagePanel());
    }

    const auto status = visage_->status();
    const auto adapter = juce::String(status.adapter.c_str());
    switch (status.state)
    {
        case VisageStatus::State::hardware:
            if (!std::exchange(visageIsActive_, true))
            {
                for (auto* child : getChildren())
                    if (!isResizeHandle(child))
                        child->setAlpha(0.0f);
                visageDiagnostic_ = "Direct3D 11: " + adapter;
                logRenderer(visageDiagnostic_ + ", first present succeeded");
            }
            break;
        case VisageStatus::State::software:
            fail("software adapter " + adapter);
            break;
        case VisageStatus::State::failed:
            fail("Direct3D present failed on " + adapter);
            break;
        case VisageStatus::State::waiting:
            if (juce::Time::getMillisecondCounter() - visageOpenedAt_ > 3000)
                fail("no successful Direct3D present");
            break;
    }
}

VisagePanel HarmonicControlEditor::makeVisagePanel() const
{
    VisagePanel panel;
    panel.dark = visageDark_;
    panel.advanced = drawerOpen_;
    panel.rms = rmsMode_;
    panel.orderEngine = ordersMode_;
    const auto meters = processor_.getMeters();
    panel.inputDb = meters.inputPeakDb;
    panel.outputDb = meters.outputPeakDb;
    panel.guard = meters.guardActive;
    panel.latency = meters.latencySamples;
    panel.oversampling = meters.effectiveOversampling;
    panel.fir = processor_.getActiveOversamplingFilterIndex() == 1;
    panel.measured = visageProbe_.valid;
    panel.probeX = visageProbe_.xyInput;
    panel.probeY = visageProbe_.xyOutput;
    panel.harmonicDbfs = visageProbe_.harmonicDbfs;
    panel.thd = visageProbe_.thdPercent;
    panel.thdAvailable = visageProbe_.thdAvailable;
    panel.evenRatio = visageProbe_.evenRatio;
    panel.oddRatio = visageProbe_.oddRatio;
    panel.controls.reserve(drawerOpen_ ? 72 : 27);

    const auto button = [&](Area area, const char* id, const juce::String& label, bool selected = false)
    {
        VisageControl control;
        control.id = id;
        control.label = label.toStdString();
        control.area = area;
        control.selected = selected;
        panel.controls.push_back(std::move(control));
    };
    const auto param = [&](Area area, int group, Style style, const juce::String& id,
                           const juce::String& label, bool enabled = true, bool bipolar = false,
                           const juce::String& suffix = juce::String{})
    {
        auto* parameter = processor_.parameters.getParameter(id);
        if (parameter == nullptr) return;
        VisageControl control;
        control.id = id.toStdString();
        control.label = label.toStdString();
        control.value = parameter->getValue();
        control.defaultValue = parameter->getDefaultValue();
        auto display = parameter->getText(control.value, 64);
        if (ordersMode_ && area == Area::main && suffix.isEmpty())
            display = juce::String(parameter->convertFrom0to1(control.value),2);
        if (suffix.isNotEmpty() && !display.endsWithIgnoreCase(suffix.trim()))
            display += suffix;
        control.text = display.toStdString();
        control.enabled = enabled;
        control.bipolar = bipolar;
        control.step = parameter->isDiscrete()
            ? 1.0f / static_cast<float>(juce::jmax(1, parameter->getNumSteps()-1)) : 0.01f;
        control.style = style;
        control.area = area;
        control.group = group;
        if (style == Style::toggle)
        {
            control.selected = control.value >= 0.5f;
            control.text = area == Area::commands ? control.label : (control.selected ? "On" : "Off");
        }
        panel.controls.push_back(std::move(control));
    };

    param(Area::header, 0, Style::choice, "hc_mode", "Mode");
    button(Area::header, "prev", "<");
    button(Area::header, "preset", presetCombo_.getText().isEmpty() ? "Current settings" : presetCombo_.getText());
    button(Area::header, "next", ">");
    button(Area::header, "save", "SAVE");
    button(Area::header, "slot_a", "A", !currentIsB_);
    button(Area::header, "slot_b", "B", currentIsB_);
    button(Area::header, "copy", "COPY");
    button(Area::header, "settings", "...");

    if (rmsMode_)
        param(Area::routes, 0, Style::choice, "rms_model", "RMS model");
    else
    {
        param(Area::routes, 0, Style::choice, amplab::harmonicOrdersEnable, "Engine");
        if (ordersMode_)
        {
            param(Area::routes, 0, Style::choice, amplab::orderTopologyModeId, "Topology");
            param(Area::routes, 0, Style::choice, amplab::orderPeakEnableId, "Peak protection");
            param(Area::routes, 0, Style::choice, amplab::orderQualityId, "Quality");
        }
        else
        {
            const auto route = static_cast<int>(processor_.parameters.getRawParameterValue("hc_harmonic_source_v2")->load());
            for (std::size_t i = 0; i < routeButtons_.size(); ++i)
            {
                const auto id = "route_" + std::to_string(i);
                button(Area::routes, id.c_str(), routeButtons_[i]->getButtonText(), static_cast<int>(i) == route);
            }
        }
    }

    for (const auto& knob : rmsMode_ ? rmsMasterKnobs_ : (ordersMode_ ? ordersMasterKnobs_ : masterKnobs_))
        param(Area::main, 0, Style::knob, knob->getComponentID(), knob->name.getText(), true,
              static_cast<int>(knob->slider.getProperties().getWithDefault("bipolar", 0)) != 0,
              knob->slider.getTextValueSuffix());
    param(Area::commands, 0, Style::toggle, "bypass", "BYPASS");
    param(Area::commands, 0, Style::choice, "delta_mode", "Monitor");
    param(Area::commands, 0, Style::toggle, "gain_match", "GAIN MATCH");
    if (!rmsMode_)
        button(Area::commands, "lab", "DSP LAB");
    if (!ordersMode_)
        button(Area::commands, "advanced", "ADVANCED", drawerOpen_);

    if (drawerOpen_ && rmsMode_)
    {
        panel.groupNames.emplace_back("RMS COLOR / QUALITY & ENGINE");
        for (std::size_t i = 0; i < rmsControls_.size(); ++i)
        {
            const auto* component = rmsControls_[i].get();
            const auto style = dynamic_cast<const juce::ComboBox*>(component) != nullptr ? Style::choice
                             : dynamic_cast<const juce::ToggleButton*>(component) != nullptr ? Style::toggle : Style::slider;
            param(Area::advanced, 0, style, component->getComponentID(), rmsLabels_[i]->getText());
        }
    }
    else if (drawerOpen_)
    {
        for (const auto& group : drawerPanels_)
            panel.groupNames.push_back(group->title.toStdString());
        for (std::size_t i = 0; i < drawerCombos_.size(); ++i)
            param(Area::advanced, comboGroups_[i], Style::choice,
                  drawerCombos_[i]->getComponentID(), drawerComboLabels_[i]->getText());
        for (std::size_t i = 0; i < drawerToggles_.size(); ++i)
            param(Area::advanced, toggleGroups_[i], Style::toggle, drawerToggles_[i]->getComponentID(),
                  drawerToggles_[i]->getButtonText(), drawerToggles_[i]->isEnabled());
        for (std::size_t i = 0; i < drawerKnobs_.size(); ++i)
            param(Area::advanced, knobGroups_[i], Style::slider, drawerKnobs_[i]->getComponentID(),
                  drawerKnobs_[i]->name.getText(), drawerKnobs_[i]->isEnabled(), false,
                  drawerKnobs_[i]->slider.getTextValueSuffix());
    }
    return panel;
}

bool HarmonicControlEditor::isVisageControlEnabled(const juce::String& id) const
{
    const auto matches = [&id](const VisageControl& control) { return control.enabled && control.id == id.toStdString(); };
    const auto panel = makeVisagePanel();
    return std::any_of(panel.controls.cbegin(), panel.controls.cend(), matches);
}

void HarmonicControlEditor::showVisageChoice(const VisageInput& input)
{
    juce::PopupMenu menu;
    if (input.id == "preset")
    {
        for (int i = 0; i < presetCombo_.getNumItems(); ++i)
        {
            const auto id = presetCombo_.getItemId(i);
            menu.addItem(id, presetCombo_.getItemText(i), true, id == presetCombo_.getSelectedId());
        }
    }
    else if (const auto* parameter = processor_.parameters.getParameter(juce::String(input.id)))
    {
        const auto texts = parameter->getAllValueStrings();
        const auto selected = juce::roundToInt(parameter->convertFrom0to1(parameter->getValue()));
        for (int i = 0; i < texts.size(); ++i)
            menu.addItem(i+1, texts[i], true, i == selected);
    }
    auto safe = juce::Component::SafePointer<HarmonicControlEditor>(this);
    menu.showMenuAsync(menuOptions(input, *this), [safe, id = juce::String(input.id)](int result)
    {
        if (safe == nullptr || !safe->visage_ || result <= 0)
            return;
        if (id == "preset")
            safe->presetCombo_.setSelectedId(result);
        else if (safe->isVisageControlEnabled(id))
            if (auto* parameter = safe->processor_.parameters.getParameter(id))
                setImmediately(*parameter, parameter->convertTo0to1(static_cast<float>(result-1)));
    });
}

void HarmonicControlEditor::handleVisageInput(VisageInput input)
{
    if (input.action == VisageAction::end)
    {
        endVisageGesture();
        return;
    }
    const juce::String id(input.id);
    auto* parameter = processor_.parameters.getParameter(id);
    if (input.action == VisageAction::change)
    {
        if (parameter != nullptr && parameter == visageGesture_)
            writeParameter(*parameter, input.value);
        return;
    }
    if (!isVisageControlEnabled(id))
        return;
    if (input.action == VisageAction::begin && parameter != nullptr)
    {
        endVisageGesture();
        visageGesture_ = parameter;
        parameter->beginChangeGesture();
        return;
    }
    if (input.action == VisageAction::set && parameter != nullptr)
    {
        endVisageGesture();
        setImmediately(*parameter, input.value);
        return;
    }
    if (input.action != VisageAction::click)
        return;

    endVisageGesture();
    if (id == "settings") showPresetOptions(menuOptions(input, *this));
    else if (id == "lab") showLab();
    else if (id == "prev") cyclePreset(-1);
    else if (id == "next") cyclePreset(1);
    else if (id == "save") savePresetFlow();
    else if (id == "slot_a" || id == "slot_b") switchSlot(id == "slot_b");
    else if (id == "copy") copyToOtherSlot();
    else if (id == "advanced")
    {
        setAdvancedOpen(!drawerOpen_);
        advancedButton_.setToggleState(drawerOpen_, juce::dontSendNotification);
    }
    else if (id.startsWith("route_"))
    {
        if (auto* route = processor_.parameters.getParameter("hc_harmonic_source_v2"))
            setImmediately(*route, route->convertTo0to1(static_cast<float>(id.getTrailingIntValue())));
    }
    else if (auto* toggle = dynamic_cast<juce::AudioParameterBool*>(parameter))
        setImmediately(*toggle, toggle->get() ? 0.0f : 1.0f);
    else
        showVisageChoice(input);
}
