#pragma once

#include "harmonic_product/HarmonicControlProcessor.h"
#include "HarmonicSignalModules.h"

#include <optional>

namespace harmonicui
{
class HarmonicLabPanel final : public juce::Component
{
public:
    explicit HarmonicLabPanel(HarmonicControlAudioProcessor& processor) : processor_(processor)
    {
        setOpaque(true);
        addAndMakeVisible(title_);
        addAndMakeVisible(location_);
        addAndMakeVisible(search_);
        addAndMakeVisible(properties_);
        title_.setFont(juce::Font(juce::FontOptions(24.0f,juce::Font::bold)));
        title_.setColour(juce::Label::textColourId,juce::Colour(0xffefefeb));
        location_.setColour(juce::Label::textColourId,juce::Colour(0xffb6c2c0));
        search_.setTextToShowWhenEmpty("Find a parameter across all modules",juce::Colour(0xffa6afaf));
        search_.setTitle("Search DSP parameters");
        search_.onTextChange = [this] { refreshControls(); };
        properties_.setMessageWhenEmpty("No matching parameters");
        for (std::size_t i = 0; i < signalModules.size(); ++i)
        {
            auto& button = buttons_[i];
            button.setButtonText(signalModules[i].title);
            button.setClickingTogglesState(true);
            button.setRadioGroupId(1);
            button.setColour(juce::TextButton::buttonColourId,juce::Colour(0xff293133));
            button.setColour(juce::TextButton::buttonOnColourId,juce::Colour(0xff2d6b60));
            button.onClick = [this,i] { select(static_cast<SignalModule>(i)); };
            addAndMakeVisible(button);
        }
        select(SignalModule::input);
        setSize(770,670);
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(juce::Colour(0xff1d2325));
        graphics.setColour(juce::Colour(0xff394346));
        graphics.drawVerticalLine(175,14.0f,static_cast<float>(getHeight()-14));
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(14);
        auto navigation = area.removeFromLeft(148);
        for (auto& button : buttons_)
        {
            button.setBounds(navigation.removeFromTop(37));
            navigation.removeFromTop(7);
        }
        area.removeFromLeft(27);
        title_.setBounds(area.removeFromTop(38));
        location_.setBounds(area.removeFromTop(32));
        search_.setBounds(area.removeFromTop(30));
        area.removeFromTop(8);
        properties_.setBounds(area);
    }

    static std::optional<SignalModule> moduleFor(const juce::String& id)
    {
        if (id == "hc_mode" || id == amplab::harmonicOrdersEnable || id == "input_db"
            || id == amplab::orderShapingEnableId || id.startsWith("hc_orders_pre")
            || id.startsWith("hc_orders_frequency_drive") || id.startsWith("hc_orders_frequency_broadband"))
            return SignalModule::input;
        if (id == amplab::orderPhaseModSourceId || id == amplab::orderTransientPhaseId)
            return SignalModule::topology;
        if (id.startsWith("hc_order_") || id.startsWith("hc_orders_phase_") || id.startsWith("hc_orders_sensitivity_")
            || id == amplab::harmonicOrdersMaster || id == amplab::orderHarmonicThresholdId)
            return SignalModule::harmonics;
        if (id.startsWith("hc_orders_sat_") || id.startsWith("hc_orders_clip"))
            return SignalModule::saturation;
        if (id.startsWith("hc_orders_topology") || id.startsWith("hc_orders_memory_to_")
            || id == amplab::orderDriveDynamicId || id == amplab::orderOscillatorToInteractionId
            || id == amplab::orderMemTransientId)
            return SignalModule::topology;
        if (id.startsWith("hc_orders_dynamics") || id.startsWith("hc_orders_detector")
            || id == amplab::orderDynProgramReleaseId || id == amplab::orderDynTransientId)
            return SignalModule::dynamics;
        if (id.startsWith("hc_orders_memory"))
            return SignalModule::memory;
        if (id.startsWith("hc_orders_interaction"))
            return SignalModule::interaction;
        if (id.startsWith("hc_orders_oscillator"))
            return SignalModule::subharmonics;
        if (id.startsWith("hc_orders_output") || id.startsWith("hc_orders_peak") || id.startsWith("hc_orders_post")
            || id == amplab::orderShapingCompensationId || id == amplab::orderQualityId
            || id == amplab::harmonicOrdersDry || id == amplab::harmonicOrdersWet
            || id == "output_db" || id == "gain_match" || id == "bypass" || id == "delta_mode")
            return SignalModule::output;
        return std::nullopt;
    }

private:
    class Control final : public juce::PropertyComponent
    {
    public:
        Control(juce::AudioProcessorValueTreeState& state, juce::RangedAudioParameter& parameter)
            : juce::PropertyComponent(displayName(parameter),34), parameter_(parameter)
        {
            const auto& id = parameter.getParameterID();
            if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(&parameter))
            {
                combo_.addItemList(choice->choices,1);
                comboBinding_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(state,id,combo_);
                control_ = &combo_;
            }
            else if (dynamic_cast<juce::AudioParameterBool*>(&parameter) != nullptr)
            {
                toggleBinding_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(state,id,toggle_);
                control_ = &toggle_;
            }
            else
            {
                slider_.setSliderStyle(juce::Slider::LinearHorizontal);
                slider_.setTextBoxStyle(juce::Slider::TextBoxRight,false,94,25);
                sliderBinding_ = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(state,id,slider_);
                const auto unit = parameter.getLabel().trim();
                if (unit.isNotEmpty())
                    slider_.setTextValueSuffix(" " + unit);
                slider_.onDragStart = [this] { dragging_ = true; };
                slider_.onDragEnd = [this] { dragging_ = false; };
                control_ = &slider_;
            }
            control_->setName(parameter.getName(90));
            addAndMakeVisible(control_);
        }

        ~Control() override
        {
            slider_.onDragStart = nullptr;
            slider_.onDragEnd = nullptr;
            if (dragging_)
            {
                sliderBinding_.reset();
                parameter_.endChangeGesture();
            }
        }

        void refresh() override {}

        void resized() override
        {
            if (control_ != nullptr)
                control_->setBounds(getLookAndFeel().getPropertyComponentContentPosition(*this).reduced(4,2));
        }

    private:
        static juce::String displayName(const juce::RangedAudioParameter& parameter)
        {
            const auto name = parameter.getName(90);
            if (name.startsWith("HC Order "))
                return name.substring(9);
            return name.startsWith("HC ") ? name.substring(3) : name;
        }

        juce::RangedAudioParameter& parameter_;
        juce::ComboBox combo_;
        juce::ToggleButton toggle_;
        juce::Slider slider_;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> comboBinding_;
        std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> toggleBinding_;
        std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> sliderBinding_;
        juce::Component* control_ = nullptr;
        bool dragging_ = false;
    };

    void select(SignalModule module)
    {
        const auto index = static_cast<std::size_t>(module);
        for (std::size_t i = 0; i < buttons_.size(); ++i)
            buttons_[i].setToggleState(i == index,juce::dontSendNotification);
        title_.setText(signalModules[index].title,juce::dontSendNotification);
        location_.setText(signalModules[index].placement,juce::dontSendNotification);
        selected_ = module;
        search_.setText({},false);
        refreshControls();
    }

    void refreshControls()
    {
        properties_.clear();
        const auto filter = search_.getText().trim();
        struct Section { juce::String title; juce::Array<juce::PropertyComponent*> controls; };
        std::vector<Section> sections;
        auto append = [&](const juce::String& title, juce::RangedAudioParameter& parameter)
        {
            auto section = std::find_if(sections.begin(),sections.end(),
                                        [&](const Section& entry) { return entry.title == title; });
            if (section == sections.end())
            {
                sections.push_back({title,{}});
                section = std::prev(sections.end());
            }
            section->controls.add(new Control(processor_.parameters,parameter));
        };
        for (auto* item : processor_.getParameters())
        {
            auto* parameter = dynamic_cast<juce::RangedAudioParameter*>(item);
            if (parameter == nullptr)
                continue;
            const auto id = parameter->getParameterID();
            const auto module = moduleFor(id);
            if (!module || (filter.isEmpty() && *module != selected_))
                continue;
            if (filter.isNotEmpty() && !parameter->getName(90).containsIgnoreCase(filter) && !id.containsIgnoreCase(filter))
                continue;
            append(filter.isNotEmpty() ? signalModules[static_cast<std::size_t>(*module)].title : sectionFor(*module,id),
                   *parameter);
        }
        if (filter.isEmpty() && selected_ == SignalModule::harmonics)
            std::stable_sort(sections.begin(),sections.end(),[](const Section& a,const Section& b)
            {
                return a.title.getTrailingIntValue() < b.title.getTrailingIntValue();
            });
        for (std::size_t i = 0; i < sections.size(); ++i)
            properties_.addSection(sections[i].title,sections[i].controls,
                                    filter.isNotEmpty() || selected_ != SignalModule::harmonics || i <= 1);
    }

    static juce::String sectionFor(SignalModule module, const juce::String& id)
    {
        if (module == SignalModule::harmonics)
        {
            if (id.startsWith("hc_orders_phase_"))
                return "Phase relationships";
            if (id.startsWith("hc_orders_sensitivity_"))
                return "Order sensitivity";
            if (!id.startsWith("hc_order_"))
                return "Harmonic bank";
            return id.fromFirstOccurrenceOf("hc_order_",false,false).upToFirstOccurrenceOf("_",false,false).toUpperCase();
        }
        if (module == SignalModule::input)
        {
            if (id.startsWith("hc_orders_pre"))
                return "Pre-EQ " + id.substring(13,14);
            if (id.startsWith("hc_orders_frequency"))
                return "Frequency-dependent drive";
            return "Engine and input";
        }
        if (module == SignalModule::output)
        {
            if (id.startsWith("hc_orders_peak"))
                return "Final peak protection";
            if (id.startsWith("hc_orders_post") || id == amplab::orderShapingCompensationId)
                return "Wet output EQ";
            return "Mix and monitoring";
        }
        if (module == SignalModule::topology)
        {
            if (id == amplab::orderTopologyModeId || id == amplab::orderTopologyParallelBlendId
                || id.startsWith("hc_orders_topology_feedback"))
                return "Routing and feedback";
            return "State connections";
        }
        if (module == SignalModule::dynamics && id.startsWith("hc_orders_detector_"))
            return "Detector and input sensitivity";
        return signalModules[static_cast<std::size_t>(module)].title;
    }

    HarmonicControlAudioProcessor& processor_;
    std::array<juce::TextButton,signalModules.size()> buttons_;
    juce::Label title_, location_;
    juce::TextEditor search_;
    juce::PropertyPanel properties_;
    SignalModule selected_ = SignalModule::input;
};

class HarmonicLabWindow final : public juce::DialogWindow
{
public:
    explicit HarmonicLabWindow(HarmonicControlAudioProcessor& processor)
        : juce::DialogWindow("Harmonic Control DSP Lab",juce::Colour(0xff1d2325),true,true)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new HarmonicLabPanel(processor),true);
        setResizable(true,true);
        setResizeLimits(640,450,1200,1200);
    }

    void closeButtonPressed() override { setVisible(false); }
};
} // namespace harmonicui
