#include "HarmonicControlEditor.h"
#include "ui/HarmonicLabPanel.h"

#include <cmath>

namespace
{
constexpr int kMargin = 14;
constexpr int kGap = 12;
constexpr int kTopBar = 52;
constexpr int kRouteH = 40;
constexpr int kDeck = 176;
constexpr int kToggles = 36;
constexpr int kRailWidth = 132;
constexpr int kDrawerH = 324;
constexpr int kMinWidth = 900;
constexpr int kMinHeight = 600;
constexpr int kMaxWidth = 1920;
constexpr int kMaxHeight = 1280;

constexpr const char* kRouteNames[5] = {
    "SATURATION", "PURE H2", "PURE H3", "BASS FOCUS", "HARD DETAIL"
};
} // namespace

HarmonicControlEditor::HarmonicControlEditor(HarmonicControlAudioProcessor& processor)
    : AudioProcessorEditor(processor), processor_(processor)
{
    setLookAndFeel(&lookAndFeel_);
    setOpaque(true);

    processor_.setEditorActive(true);

    buildTopBar();
    buildRouteBar();
    buildHeroSection();
    buildMasterKnobDeck();
    buildToggleBar();
    buildAdvancedDrawer();
    buildRmsControls();
    updateMode();

    setResizable(true, true);
    setResizeLimits(kMinWidth, kMinHeight, kMaxWidth, kMaxHeight);
    setSize(1200, 780);

#if HC_ENABLE_VISAGE
    initialiseVisagePreferences();
#endif
    timerCallback();
    startTimerHz(40);
}

HarmonicControlEditor::~HarmonicControlEditor()
{
    stopTimer();
    labWindow_.reset();
#if HC_ENABLE_VISAGE
    detachVisage();
#endif
    processor_.setEditorActive(false);
    setLookAndFeel(nullptr);
}

void HarmonicControlEditor::buildTopBar()
{
    titleLabel_.setText("HARMONIC CONTROL", juce::dontSendNotification);
    titleLabel_.setFont(juce::FontOptions(17.0f, juce::Font::bold));
    titleLabel_.setColour(juce::Label::textColourId, limiterui::theme::text);
    addAndMakeVisible(titleLabel_);

    subtitleLabel_.setText("Miawy Research", juce::dontSendNotification);
    subtitleLabel_.setFont(juce::FontOptions(9.5f));
    subtitleLabel_.setColour(juce::Label::textColourId, limiterui::theme::muted);
    addAndMakeVisible(subtitleLabel_);

    statusLabel_.setJustificationType(juce::Justification::centredRight);
    statusLabel_.setColour(juce::Label::textColourId, limiterui::theme::muted);
    statusLabel_.setFont(juce::FontOptions(10.0f));
    addAndMakeVisible(statusLabel_);

    // A/B Buttons
    baselineState_ = processor_.parameters.copyState();
    slotAState_ = baselineState_.createCopy();
    slotBState_ = baselineState_.createCopy();

    for (auto* button : { &abA_, &abB_ })
    {
        button->setClickingTogglesState(true);
        button->setRadioGroupId(1512);
        button->setColour(juce::TextButton::textColourOnId, limiterui::theme::accent);
        button->setColour(juce::TextButton::textColourOffId, limiterui::theme::muted);
        addAndMakeVisible(button);
    }
    abA_.setToggleState(true, juce::dontSendNotification);
    abA_.onClick = [this] { if (abA_.getToggleState()) switchSlot(false); };
    abB_.onClick = [this] { if (abB_.getToggleState()) switchSlot(true); };

    copyButton_.setColour(juce::TextButton::textColourOffId, limiterui::theme::text);
    copyButton_.setTooltip("Copy current settings to other slot");
    copyButton_.onClick = [this] { copyToOtherSlot(); };
    addAndMakeVisible(copyButton_);

    // Presets
    presetCombo_.setTooltip("Factory and user presets");
    presetCombo_.onChange = [this]
    {
        const auto id = presetCombo_.getSelectedId();
        if (id <= 0)
            return;
        if (id < 1000)
            processor_.setCurrentProgram(id - 1);
        else if (const auto index = id - 1000; index < userPresets_.size())
            loadUserPreset(userPresets_.getReference(index));
    };
    addAndMakeVisible(presetCombo_);

    presetPrev_.setTooltip("Previous preset");
    presetPrev_.onClick = [this] { cyclePreset(-1); };
    addAndMakeVisible(presetPrev_);

    presetNext_.setTooltip("Next preset");
    presetNext_.onClick = [this] { cyclePreset(1); };
    addAndMakeVisible(presetNext_);

    saveButton_.setColour(juce::TextButton::textColourOffId, limiterui::theme::accent);
    saveButton_.setTooltip("Save user preset");
    saveButton_.onClick = [this] { savePresetFlow(); };
    addAndMakeVisible(saveButton_);

    menuButton_.setColour(juce::TextButton::textColourOffId, limiterui::theme::muted);
    menuButton_.setTooltip("Preset options");
    menuButton_.onClick = [this]
    {
        showPresetOptions(juce::PopupMenu::Options().withTargetComponent(&menuButton_));
    };
    addAndMakeVisible(menuButton_);
    refreshUserPresets(-1);
}

void HarmonicControlEditor::showPresetOptions(juce::PopupMenu::Options options)
{
    juce::PopupMenu menu;
    menu.addItem(1, selectedUserPreset_.existsAsFile()
                     ? juce::String("Delete \"") + selectedUserPreset_.getFileNameWithoutExtension() + "\""
                     : juce::String("Delete current preset"),
                 selectedUserPreset_.existsAsFile());
    menu.addSeparator();
    menu.addItem(2, "Open presets folder");
    menu.addItem(3, "Refresh list");
#if HC_ENABLE_VISAGE
    juce::PopupMenu renderer, theme;
    renderer.addItem(4, "Visage (Direct3D 11)", true, visageRequested_);
    renderer.addItem(5, "JUCE", true, !visageRequested_);
    theme.addItem(6, "Light", true, !visageDark_);
    theme.addItem(7, "Dark", true, visageDark_);
    menu.addSeparator();
    menu.addSubMenu("Renderer", renderer);
    menu.addSubMenu("Visage theme", theme);
    if (visageDiagnostic_.isNotEmpty())
        menu.addItem(8, visageDiagnostic_, false);
#endif

    auto safe = juce::Component::SafePointer<HarmonicControlEditor>(this);
    menu.showMenuAsync(options,
        [safe](int result)
        {
            if (safe == nullptr)
                return;
            if (result == 1)
            {
                if (safe->selectedUserPreset_.deleteFile())
                {
                    safe->selectedUserPreset_ = juce::File();
                    safe->refreshUserPresets(-1);
                }
            }
            else if (result == 2)
            {
                auto folder = harmonicui::PresetManager::defaultDirectory();
                folder.createDirectory();
                folder.startAsProcess();
            }
            else if (result == 3)
            {
                safe->refreshUserPresets(-1);
            }
#if HC_ENABLE_VISAGE
            else if (result == 4 || result == 5)
            {
                safe->setVisageRequested(result == 4);
            }
            else if (result == 6 || result == 7)
            {
                safe->visageDark_ = result == 7;
                safe->saveVisagePreferences();
                safe->updateVisage();
            }
#endif
        });
}

void HarmonicControlEditor::showLab()
{
    if (labWindow_ == nullptr)
    {
        labWindow_ = std::make_unique<harmonicui::HarmonicLabWindow>(processor_);
        labWindow_->centreWithSize(770,670);
    }
    labWindow_->setVisible(true);
    labWindow_->toFront(true);
}

void HarmonicControlEditor::buildRouteBar()
{
    modeCombo_.setComponentID("hc_mode");
    modeCombo_.addItem("Harmonic", 1);
    modeCombo_.addItem("RMS Color", 2);
    addAndMakeVisible(modeCombo_);
    modeAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        processor_.parameters, "hc_mode", modeCombo_);
    modeCombo_.onChange = [this] { timerCallback(); resized(); };
    rmsModelCombo_.setComponentID("rms_model");
    if (auto* p = dynamic_cast<juce::AudioParameterChoice*>(processor_.parameters.getParameter("rms_model")))
        rmsModelCombo_.addItemList(p->choices, 1);
    addChildComponent(rmsModelCombo_);
    rmsModelAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        processor_.parameters, "rms_model", rmsModelCombo_);
    const auto bind = [this](juce::ComboBox& control, const char* id, const char* label, std::size_t slot)
    {
        control.setComponentID(id);
        control.setTitle(label);
        control.setTooltip(label);
        if (const auto* parameter = dynamic_cast<juce::AudioParameterChoice*>(processor_.parameters.getParameter(id)))
            control.addItemList(parameter->choices,1);
        addChildComponent(control);
        ordersRouteAttachments_[slot] = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
            processor_.parameters,id,control);
    };
    bind(orderEngineCombo_,amplab::harmonicOrdersEnable,"Harmonic engine",0);
    bind(orderTopologyCombo_,amplab::orderTopologyModeId,"Topology",1);
    bind(orderProtectionCombo_,amplab::orderPeakEnableId,"Final peak protection",2);
    orderProtectionCombo_.changeItemText(1,"Peak protection off");
    orderProtectionCombo_.changeItemText(2,"Peak protection on");
    bind(orderQualityCombo_,amplab::orderQualityId,"Order quality",3);
    for (int i = 0; i < 5; ++i)
    {
        auto button = std::make_unique<juce::TextButton>(kRouteNames[i]);
        button->setClickingTogglesState(true);
        button->setRadioGroupId(1511);
        button->setColour(juce::TextButton::textColourOnId, limiterui::theme::text);
        button->setColour(juce::TextButton::textColourOffId, limiterui::theme::muted);
        button->onClick = [this, i]
        {
            if (auto* param = processor_.parameters.getParameter("hc_harmonic_source_v2"))
            {
                param->beginChangeGesture();
                param->setValueNotifyingHost(param->convertTo0to1(static_cast<float>(i)));
                param->endChangeGesture();
            }
        };
        addAndMakeVisible(*button);
        routeButtons_[static_cast<std::size_t>(i)] = std::move(button);
    }

    if (auto* param = processor_.parameters.getRawParameterValue("hc_harmonic_source_v2"))
    {
        const int idx = std::clamp(static_cast<int>(param->load()), 0, 4);
        routeButtons_[static_cast<std::size_t>(idx)]->setToggleState(true, juce::dontSendNotification);
    }
}

void HarmonicControlEditor::buildHeroSection()
{
    addAndMakeVisible(transferDisplay_);
    addAndMakeVisible(spectrumDisplay_);
    addAndMakeVisible(meterRail_);
}

void HarmonicControlEditor::buildMasterKnobDeck()
{
    struct Spec { const char* id; const char* name; const char* suffix; bool bipolar; int dec; };
    const Spec specs[8] = {
        { "input_db", "INPUT", " dB", true, 1 },
        { "hc_drive_db", "DRIVE", " dB", false, 1 },
        { "hc_defuzz", "DE-FUZZ", "", false, 2 },
        { "hc_cutoff_hz", "CUTOFF", " Hz", false, 0 },
        { "hc_slope", "SLOPE", "", false, 0 },
        { "hc_residual_mix", "MIX", "", true, 2 },
        { "hc_state_depth", "STATE", "", false, 2 },
        { "output_db", "OUTPUT", " dB", true, 1 }
    };

    const Spec orders[] = {
        { "input_db", "INPUT", " dB", true, 1 },
        { amplab::harmonicOrdersMaster, "HARMONICS", "", false, 2 },
        { amplab::harmonicOrderAmplitudeIds[0], "H1", "", false, 2 },
        { amplab::harmonicOrderAmplitudeIds[1], "H2", "", false, 2 },
        { amplab::harmonicOrderAmplitudeIds[2], "H3", "", false, 2 },
        { amplab::harmonicOrdersDry, "DRY", "", false, 2 },
        { amplab::harmonicOrdersWet, "WET", "", false, 2 },
        { "output_db", "OUTPUT", " dB", true, 1 }
    };
    const auto addDeck = [this](const auto& entries, auto& deck)
    {
        for (const auto& spec : entries)
        {
            auto cell = std::make_unique<harmonicui::HarmonicKnobCell>(
                processor_.parameters,spec.id,spec.name,spec.suffix,spec.bipolar,spec.dec,false);
            cell->setComponentID(spec.id);
            addAndMakeVisible(*cell);
            deck.push_back(std::move(cell));
        }
    };
    addDeck(specs,masterKnobs_);
    addDeck(orders,ordersMasterKnobs_);
}

void HarmonicControlEditor::buildToggleBar()
{
    bypassButton_.setColour(juce::ToggleButton::textColourId, limiterui::theme::text);
    addAndMakeVisible(bypassButton_);
    bypassAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        processor_.parameters, "bypass", bypassButton_);

    if (auto* choiceParam = dynamic_cast<juce::AudioParameterChoice*>(
            processor_.parameters.getParameter("delta_mode")))
    {
        monitorCombo_.addItemList(choiceParam->choices, 1);
    }
    monitorCombo_.setTooltip("Delta monitor mode");
    addAndMakeVisible(monitorCombo_);
    monitorAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
        processor_.parameters, "delta_mode", monitorCombo_);

    gainMatchButton_.setColour(juce::ToggleButton::textColourId, limiterui::theme::text);
    gainMatchButton_.setTooltip("Apply the inverse input gain after processing (fixed gain compensation)");
    addAndMakeVisible(gainMatchButton_);
    gainMatchAttachment_ = std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
        processor_.parameters, "gain_match", gainMatchButton_);

    advancedButton_.setColour(juce::TextButton::textColourOffId, limiterui::theme::muted);
    advancedButton_.setColour(juce::TextButton::textColourOnId, limiterui::theme::accent);
    advancedButton_.setClickingTogglesState(true);
    advancedButton_.onClick = [this] { setAdvancedOpen(advancedButton_.getToggleState()); };
    addAndMakeVisible(advancedButton_);
    labButton_.setColour(juce::TextButton::textColourOffId,limiterui::theme::accent);
    labButton_.setTooltip("Open all Harmonic Control modules by signal stage");
    labButton_.onClick = [this] { showLab(); };
    addAndMakeVisible(labButton_);
}

void HarmonicControlEditor::buildAdvancedDrawer()
{
    drawerViewport_.setScrollBarsShown(true, false);
    drawerViewport_.setViewedComponent(&drawerContent_, false);
    addChildComponent(drawerViewport_);

    const char* titles[8] = {
        "SATURATION", "SHAPING EQ", "TOPOLOGY", "ADAA QUALITY",
        "POST CLIP", "BASS FOCUS", "STATE ENV", "I/O & SYSTEM"
    };

    for (const auto* title : titles)
    {
        auto panel = std::make_unique<harmonicui::GroupPanel>(title);
        drawerContent_.addAndMakeVisible(*panel);
        drawerPanels_.push_back(std::move(panel));
    }

    int group = 0;
    auto addKnob = [this, &group](const char* id, const char* name, const char* suffix, bool bipolar, int dec)
    {
        auto knob = std::make_unique<harmonicui::HarmonicKnobCell>(
            processor_.parameters, id, name, suffix, bipolar, dec, true);
        knob->setComponentID(id);
        drawerContent_.addAndMakeVisible(*knob);
        knobGroups_.push_back(group);
        drawerKnobs_.push_back(std::move(knob));
    };

    auto addCombo = [this, &group](const char* id, const char* label)
    {
        auto lbl = std::make_unique<juce::Label>("", label);
        lbl->setFont(juce::FontOptions(8.5f, juce::Font::bold));
        lbl->setColour(juce::Label::textColourId, limiterui::theme::muted);
        drawerContent_.addAndMakeVisible(*lbl);
        drawerComboLabels_.push_back(std::move(lbl));

        auto combo = std::make_unique<juce::ComboBox>();
        combo->setComponentID(id);
        comboGroups_.push_back(group);
        if (auto* cp = dynamic_cast<juce::AudioParameterChoice*>(processor_.parameters.getParameter(id)))
            combo->addItemList(cp->choices, 1);
        drawerContent_.addAndMakeVisible(*combo);
        drawerComboAttachments_.push_back(
            std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(
                processor_.parameters, id, *combo));
        drawerCombos_.push_back(std::move(combo));
    };

    auto addToggle = [this, &group](const char* id, const char* label)
    {
        auto toggle = std::make_unique<juce::ToggleButton>(label);
        toggle->setComponentID(id);
        toggleGroups_.push_back(group);
        toggle->setColour(juce::ToggleButton::textColourId, limiterui::theme::text);
        drawerContent_.addAndMakeVisible(*toggle);
        drawerToggleAttachments_.push_back(
            std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(
                processor_.parameters, id, *toggle));
        drawerToggles_.push_back(std::move(toggle));
    };

    // Group 0: SATURATION
    addCombo("hc_saturation_profile", "PROFILE");
    addCombo("hc_waveshaper", "WAVESHAPER");
    addCombo("hc_transfer_profile", "TRANSFER");
    addCombo("hc_spread", "SPREAD");
    addKnob("hc_positive_shape", "POS SHAPE", " %", false, 1);
    addKnob("hc_negative_shape", "NEG SHAPE", " %", false, 1);

    group = 1;
    // Group 1: SHAPING EQ
    addKnob("hc_shaping_low_pre_db", "L PRE", " dB", true, 1);
    addKnob("hc_shaping_low_post_db", "L POST", " dB", true, 1);
    addKnob("hc_shaping_mid_pre_db", "M PRE", " dB", true, 1);
    addKnob("hc_shaping_mid_post_db", "M POST", " dB", true, 1);
    addKnob("hc_shaping_high_pre_db", "H PRE", " dB", true, 1);
    addKnob("hc_shaping_high_post_db", "H POST", " dB", true, 1);
    addKnob("hc_shaping_low_hz", "L FREQ", " Hz", false, 0);
    addKnob("hc_shaping_mid_hz", "M FREQ", " Hz", false, 0);
    addKnob("hc_shaping_high_hz", "H FREQ", " Hz", false, 0);
    addCombo("hc_shaping_low_filter", "L FILT");
    addCombo("hc_shaping_mid_filter", "M FILT");
    addCombo("hc_shaping_high_filter", "H FILT");

    group = 2;
    // Group 2: TOPOLOGY
    addCombo("hc_topology", "TOPOLOGY");
    addCombo("hc_round3_candidate", "ROUND 3");
    addCombo("hc_round4_candidate", "ROUND 4 (PDC)");
    addCombo("harmonic_antialias_candidate", "ANTIALIAS");

    group = 3;
    // Group 3: ADAA QUALITY
    addCombo("adaa_quality", "ADAA QUALITY");
    addKnob("harmonic_extended_adaa_d0_amount", "EXT D0 AMT", "", false, 2);

    group = 4;
    // Group 4: POST CLIP
    addToggle("hc_post_hard_clip", "POST CLIP");
    addKnob("hc_post_clip_detail_preservation", "CLIP DETAIL", "", false, 2);
    addKnob("hc_hard_detail_preservation", "HARD DETAIL", "", false, 2);
    addKnob("hc_hard_detail_knee", "KNEE", " %", false, 1);
    addKnob("hc_hard_detail_asymmetry", "ASYM", " %", true, 1);

    group = 5;
    // Group 5: BASS FOCUS
    addKnob("hc_bass_focus_split_hz", "SPLIT HZ", " Hz", false, 0);
    addKnob("hc_bass_focus_drive", "DRIVE", " %", false, 1);
    addKnob("hc_bass_focus_tone", "TONE", " %", true, 1);
    addKnob("hc_bass_focus_sustain", "SUSTAIN", " %", false, 1);
    addToggle("hc_bass_focus_split_mode", "SPLIT MODE");
    addKnob("hc_bass_focus_dry_db", "DRY BASS", " dB", true, 1);
    addKnob("hc_bass_focus_wet_db", "WET HARM", " dB", true, 1);
    addKnob("hc_bass_focus_top_db", "TOP BAND", " dB", true, 1);

    group = 6;
    // Group 6: STATE ENV
    addKnob("hc_state_attack_ms", "ATTACK", " ms", false, 1);
    addKnob("hc_state_release_ms", "RELEASE", " ms", false, 0);

    group = 7;
    // Group 7: I/O & SYSTEM
    addCombo("oversampling", "OVERSAMPLING");
    addCombo("oversampling_filter", "OS FILTER");
}

void HarmonicControlEditor::setAdvancedOpen(bool open)
{
    drawerOpen_ = open;
    drawerViewport_.setVisible(open && !rmsMode_ && !ordersMode_);
    rmsViewport_.setVisible(open && rmsMode_);
    advancedButton_.setToggleState(open, juce::dontSendNotification);
    resized();
}

void HarmonicControlEditor::paint(juce::Graphics& g)
{
    g.fillAll(limiterui::theme::window);
}

void HarmonicControlEditor::resized()
{
    const int innerW = getWidth() - 2 * kMargin;
    int y = kMargin;

    // TopBar
    titleLabel_.setBounds(kMargin, y + 4, 180, 24);
    subtitleLabel_.setBounds(kMargin, y + 28, 180, 16);

    int rx = getWidth() - kMargin;
    menuButton_.setBounds(rx - 32, y + 12, 32, 26);
    rx -= 38;
    saveButton_.setBounds(rx - 52, y + 12, 52, 26);
    rx -= 58;

    const int comboW = getWidth() >= 1000 ? 180 : 130;
    presetCombo_.setBounds(rx - comboW, y + 12, comboW, 26);
    rx -= comboW + 4;

    if (getWidth() >= 1000)
    {
        presetNext_.setBounds(rx - 26, y + 12, 24, 26);
        rx -= 28;
        presetPrev_.setBounds(rx - 26, y + 12, 24, 26);
        rx -= 32;
        presetNext_.setVisible(true);
        presetPrev_.setVisible(true);
    }
    else
    {
        presetNext_.setVisible(false);
        presetPrev_.setVisible(false);
    }

    copyButton_.setBounds(rx - 50, y + 12, 50, 26);
    rx -= 54;
    abB_.setBounds(rx - 32, y + 12, 32, 26);
    rx -= 36;
    abA_.setBounds(rx - 32, y + 12, 32, 26);
    rx -= 44;

    const bool showStatus = rx - 160 > kMargin + 188;
    statusLabel_.setVisible(showStatus);
    if (showStatus)
        statusLabel_.setBounds(rx - 160, y + 16, 150, 18);

    y += kTopBar + kGap;

    // Fixed heights
    const int deckHeight = drawerOpen_ ? std::clamp(getHeight() - 502, 98, kDeck) : kDeck;
    const int fixedH = kTopBar + kGap + kRouteH + kGap + deckHeight + kGap + kToggles + kMargin;
    const int availableHero = getHeight() - fixedH - 2 * kGap - kMargin;
    const int drawerHeight = drawerOpen_ ? std::min(kDrawerH, std::max(110, availableHero - 150 - kGap)) : 0;
    const int heroH = std::max(130, availableHero - (drawerOpen_ ? drawerHeight + kGap : 0));

    // Route Bar (Spans full width above Hero, left of rail)
    const int heroFullW = innerW - kRailWidth - kGap;
    modeCombo_.setBounds(kMargin, y + 5, 145, 30);
    rmsModelCombo_.setBounds(kMargin + 157, y + 5, std::min(460, heroFullW - 157), 30);
    orderEngineCombo_.setBounds(kMargin + 157,y+5,107,30);
    const auto routesStart = kMargin+276;
    const int routeSegW = (innerW - 276) / 5;
    for (int i = 0; i < 5; ++i)
    {
        routeButtons_[static_cast<std::size_t>(i)]->setBounds(
            routesStart + i * routeSegW, y, routeSegW - 2, kRouteH);
    }
    const auto orderWidth = (innerW-276-2*kGap)/3;
    orderTopologyCombo_.setBounds(routesStart,y+5,orderWidth,30);
    orderProtectionCombo_.setBounds(routesStart+orderWidth+kGap,y+5,orderWidth,30);
    orderQualityCombo_.setBounds(routesStart+2*(orderWidth+kGap),y+5,orderWidth,30);

    y += kRouteH + kGap;

    // Hero Row: Transfer is STRICT 1:1 SQUARE (width = height)
    const int transferW = std::min(heroH, std::max(130, heroFullW - 360 - kGap));
    const int spectrumX = kMargin + transferW + kGap;
    const int spectrumW = std::max(80, kMargin + heroFullW - spectrumX);

    transferDisplay_.setBounds(kMargin, y, transferW, transferW);
    spectrumDisplay_.setBounds(spectrumX, y, spectrumW, heroH);
    meterRail_.setBounds(kMargin + innerW - kRailWidth, y, kRailWidth, heroH);

    y += heroH + kGap;

    // Master Knob Deck
    const int cellW = innerW / 8;
    for (int i = 0; i < 8; ++i)
    {
        masterKnobs_[static_cast<std::size_t>(i)]->setBounds(
            kMargin + i * cellW, y, cellW, deckHeight);
        rmsMasterKnobs_[static_cast<std::size_t>(i)]->setBounds(kMargin + i * cellW, y, cellW, deckHeight);
        ordersMasterKnobs_[static_cast<std::size_t>(i)]->setBounds(kMargin + i * cellW, y, cellW, deckHeight);
    }

    y += deckHeight + 10;

    // Toggle Row
    bypassButton_.setBounds(kMargin, y + 4, 88, 26);
    monitorCombo_.setBounds(kMargin + 96, y + 4, 180, 26);
    gainMatchButton_.setBounds(kMargin + 286, y + 4, 108, 26);
    advancedButton_.setBounds(getWidth() - kMargin - 110, y + 4, 110, 26);
    labButton_.setBounds(getWidth()-kMargin-(ordersMode_ ? 110 : 230),y+4,110,26);

    y += kToggles + kGap;

    // Advanced Drawer
    if (drawerOpen_)
    {
        drawerViewport_.setBounds(kMargin, y, innerW, drawerHeight);
        rmsViewport_.setBounds(kMargin, y, innerW, drawerHeight);
        layoutDrawerContent();
    }
}

void HarmonicControlEditor::layoutDrawerContent()
{
    const int cols = getWidth() >= 1100 ? 4 : 2;
    const int panelW = (drawerViewport_.getWidth() - (cols - 1) * kGap - 16) / cols;
    int y = 0;
    for (int row = 0; row * cols < static_cast<int>(drawerPanels_.size()); ++row)
    {
        int rowHeight = 0;
        for (int col = 0; col < cols; ++col)
        {
            const int group = row * cols + col;
            if (group >= static_cast<int>(drawerPanels_.size())) break;
            const int x = col * (panelW + kGap);
            int cy = y + 26;
            for (std::size_t i = 0; i < drawerCombos_.size(); ++i)
                if (comboGroups_[i] == group)
                {
                    drawerComboLabels_[i]->setBounds(x + 8, cy, 82, 22);
                    drawerCombos_[i]->setBounds(x + 92, cy, panelW - 100, 22);
                    cy += 30;
                }
            for (std::size_t i = 0; i < drawerToggles_.size(); ++i)
                if (toggleGroups_[i] == group)
                { drawerToggles_[i]->setBounds(x + 8, cy, panelW - 16, 22); cy += 30; }
            int slot = 0;
            const int knobW = (panelW - 16) / 3;
            for (std::size_t i = 0; i < drawerKnobs_.size(); ++i)
                if (knobGroups_[i] == group)
                {
                    drawerKnobs_[i]->setBounds(x + 8 + (slot % 3) * knobW, cy + (slot / 3) * 82, knobW, 76);
                    ++slot;
                }
            const int h = cy - y + ((slot + 2) / 3) * 82 + 8;
            drawerPanels_[static_cast<std::size_t>(group)]->setBounds(x, y, panelW, h);
            rowHeight = std::max(rowHeight, h);
        }
        y += rowHeight + kGap;
    }
    drawerContent_.setSize(drawerViewport_.getWidth() - 16, y);
    const int rmsCols = getWidth() >= 1100 ? 4 : 3;
    const int w = (rmsViewport_.getWidth() - 16) / rmsCols;
    for (std::size_t i = 0; i < rmsControls_.size(); ++i)
    {
        const int x = static_cast<int>(i % rmsCols) * w;
        const int ry = static_cast<int>(i / rmsCols) * 70;
        rmsLabels_[i]->setBounds(x + 8, ry + 4, w - 16, 22);
        rmsControls_[i]->setBounds(x + 8, ry + 28, w - 16, 32);
    }
    rmsContent_.setSize(rmsViewport_.getWidth() - 16, static_cast<int>((rmsControls_.size() + rmsCols - 1) / rmsCols) * 70);
}

void HarmonicControlEditor::buildRmsControls()
{
    const char* ids[8] = { "input_db", "rms_drive_db", "rms_color", "rms_headroom_db", "rms_attack_ms", "rms_release_ms", "rms_mix", "output_db" };
    const char* labels[8] = { "INPUT", "DRIVE", "COLOR", "HEADROOM", "ATTACK", "RELEASE", "MIX", "OUTPUT" };
    for (int i = 0; i < 8; ++i)
    {
        auto knob = std::make_unique<harmonicui::HarmonicKnobCell>(processor_.parameters, ids[i], labels[i],
            i == 4 || i == 5 ? " ms" : i == 0 || i == 1 || i == 3 || i == 7 ? " dB" : "", i == 0 || i == 2 || i == 3 || i == 7, 2, false);
        knob->setComponentID(ids[i]);
        addChildComponent(*knob);
        rmsMasterKnobs_.push_back(std::move(knob));
    }
    rmsViewport_.setViewedComponent(&rmsContent_, false);
    rmsViewport_.setScrollBarsShown(true, false);
    addChildComponent(rmsViewport_);
    for (auto* base : processor_.getParameters())
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*>(base);
        if (p == nullptr) continue;
        const auto id = p->getParameterID();
        if (!(id.startsWith("rms_") || id == "oversampling" || id == "oversampling_filter" || id == "harmonic_antialias_candidate" || id == "adaa_quality")) continue;
        if (id == "rms_model") continue;
        bool primary = false;
        for (const auto* pid : ids) primary = primary || id == pid;
        if (primary) continue;
        auto label = std::make_unique<juce::Label>();
        label->setText(p->getName(64), juce::dontSendNotification);
        label->setColour(juce::Label::textColourId, limiterui::theme::muted);
        label->setFont(juce::FontOptions(11.0f));
        rmsContent_.addAndMakeVisible(*label);
        rmsLabels_.push_back(std::move(label));
        std::unique_ptr<juce::Component> control;
        if (auto* choice = dynamic_cast<juce::AudioParameterChoice*>(p))
        {
            auto combo = std::make_unique<juce::ComboBox>();
            combo->addItemList(choice->choices, 1);
            rmsComboAttachments_.push_back(std::make_unique<juce::AudioProcessorValueTreeState::ComboBoxAttachment>(processor_.parameters, id, *combo));
            control = std::move(combo);
        }
        else if (dynamic_cast<juce::AudioParameterBool*>(p) != nullptr)
        {
            auto toggle = std::make_unique<juce::ToggleButton>("Enabled");
            rmsButtonAttachments_.push_back(std::make_unique<juce::AudioProcessorValueTreeState::ButtonAttachment>(processor_.parameters, id, *toggle));
            control = std::move(toggle);
        }
        else
        {
            auto slider = std::make_unique<juce::Slider>();
            slider->setSliderStyle(juce::Slider::LinearHorizontal);
            slider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 74, 24);
            rmsSliderAttachments_.push_back(std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment>(processor_.parameters, id, *slider));
            control = std::move(slider);
        }
        control->setComponentID(id);
        rmsContent_.addAndMakeVisible(*control);
        rmsControls_.push_back(std::move(control));
    }
}

void HarmonicControlEditor::updateMode()
{
    const bool rms = processor_.parameters.getRawParameterValue("hc_mode")->load() >= 0.5f;
    const bool orders = !rms && processor_.parameters.getRawParameterValue(amplab::harmonicOrdersEnable)->load() >= 0.5f;
    const auto modeChanged = rms != rmsMode_ || orders != ordersMode_;
#if HC_ENABLE_VISAGE
    if (modeChanged)
        endVisageGesture();
#endif
    rmsMode_ = rms;
    ordersMode_ = orders;
    for (auto& button : routeButtons_) button->setVisible(!rms && !orders);
    for (auto& knob : masterKnobs_) knob->setVisible(!rms && !orders);
    for (auto& knob : ordersMasterKnobs_) knob->setVisible(orders);
    for (auto& knob : rmsMasterKnobs_) knob->setVisible(rmsMode_);
    rmsModelCombo_.setVisible(rmsMode_);
    orderEngineCombo_.setVisible(!rms);
    orderTopologyCombo_.setVisible(orders);
    orderProtectionCombo_.setVisible(orders);
    orderQualityCombo_.setVisible(orders);
    labButton_.setVisible(!rms);
    advancedButton_.setVisible(!orders);
    if (orders && drawerOpen_)
        setAdvancedOpen(false);
    drawerViewport_.setVisible(drawerOpen_ && !rms && !orders);
    rmsViewport_.setVisible(drawerOpen_ && rmsMode_);
    if (modeChanged)
        resized();
}

void HarmonicControlEditor::timerCallback()
{
    updateMode();
    const auto meters = processor_.getMeters();

    int routeIdx = 0;
    if (auto* p = processor_.parameters.getRawParameterValue("hc_harmonic_source_v2"))
        routeIdx = std::clamp(static_cast<int>(p->load()), 0, 4);

    for (int i = 0; i < 5; ++i)
        routeButtons_[static_cast<std::size_t>(i)]->setToggleState(i == routeIdx, juce::dontSendNotification);

    // Update MeterRail
    harmonicui::HarmonicMeterRail::State railState;
    railState.inDb = meters.inputPeakDb;
    railState.outDb = meters.outputPeakDb;
    railState.latencySamples = meters.latencySamples;
    railState.oversamplingFactor = meters.effectiveOversampling;
    railState.isLinearPhase = processor_.getActiveOversamplingFilterIndex() == 1;
    railState.guardActive = meters.guardActive;
    railState.routeIndex = rmsMode_ ? 5 : (ordersMode_ ? 6 : routeIdx);
#if HC_ENABLE_VISAGE
    if (!visageIsActive_)
#endif
        meterRail_.update(railState);

    // Snapshot only when a relevant parameter changes; all rendering is off the audio/UI threads.
    std::vector<float> values;
    values.reserve(static_cast<std::size_t>(processor_.getParameters().size()));
    for (auto* base : processor_.getParameters())
    {
        auto* p = dynamic_cast<juce::RangedAudioParameter*>(base);
        if (p != nullptr && p->getParameterID() != "delta_mode" && p->getParameterID() != "bypass")
            values.push_back(p->getValue());
    }
    if (values != probeParameters_)
    {
        probeParameters_ = std::move(values);
        transferDisplay_.setProbe({});
        spectrumDisplay_.setProbe({});
#if HC_ENABLE_VISAGE
        visageProbe_ = {};
#endif
        probeChangedAt_ = juce::Time::getMillisecondCounter();
        probeRequestPending_ = true;
    }
    if (probeRequestPending_ && juce::Time::getMillisecondCounter() - probeChangedAt_ >= 150)
    {
        probeRequestPending_ = false;
        probeAnalysis_.request(processor_.parameters.copyState());
    }
    harmonicui::HarmonicProbeResult probe;
    if (!probeRequestPending_ && probeAnalysis_.takeLatest(probe))
    {
        transferDisplay_.setProbe(probe);
        spectrumDisplay_.setProbe(probe);
#if HC_ENABLE_VISAGE
        visageProbe_ = probe;
#endif
    }

    for (auto& knob : rmsMasterKnobs_) knob->refresh();
    // Refresh knobs
    for (auto& knob : masterKnobs_)
        knob->refresh();
    for (auto& knob : drawerKnobs_)
        knob->refresh();

    updateContextSensitivity();

    // TopBar Status
    statusLabel_.setText("PDC " + juce::String(meters.latencySamples)
                             + "   OS " + juce::String(meters.effectiveOversampling) + "x"
                             + (railState.isLinearPhase ? " FIR" : " IIR"),
                         juce::dontSendNotification);
#if HC_ENABLE_VISAGE
    updateVisage();
#endif
}

void HarmonicControlEditor::updateContextSensitivity()
{
    const int route = static_cast<int>(processor_.parameters.getRawParameterValue("hc_harmonic_source_v2")->load());
    const bool postClip = processor_.parameters.getRawParameterValue("hc_post_hard_clip")->load() >= 0.5f;
    for (auto& knob : drawerKnobs_)
    {
        const auto id = knob->getComponentID();
        bool enabled = true;
        if (id.startsWith("hc_bass_focus_")) enabled = route == 3;
        else if (id.startsWith("hc_hard_detail_")) enabled = route == 4;
        else if (id == "hc_post_clip_detail_preservation") enabled = postClip && route != 4;
        else if (id == "hc_positive_shape" || id == "hc_negative_shape") enabled = route == 0;
        knob->setEnabled(enabled);
    }
    for (auto& toggle : drawerToggles_)
        if (toggle->getComponentID() == "hc_bass_focus_split_mode") toggle->setEnabled(route == 3);
}

// ------------------------------------------------------------- Presets & A/B ---
void HarmonicControlEditor::rebuildPresetCombo(int selectUserIndex)
{
    presetCombo_.clear(juce::dontSendNotification);
    for (int index = 0; index < processor_.getNumPrograms(); ++index)
        presetCombo_.addItem(processor_.getProgramName(index).isEmpty() ? "Current settings" : processor_.getProgramName(index), index + 1);

    if (!userPresets_.isEmpty())
    {
        presetCombo_.addSeparator();
        for (int index = 0; index < userPresets_.size(); ++index)
            presetCombo_.addItem(userPresets_.getReference(index).getFileNameWithoutExtension(),
                                 1000 + index);
    }

    if (selectUserIndex >= 0 && selectUserIndex < userPresets_.size())
        presetCombo_.setSelectedId(1000 + selectUserIndex, juce::dontSendNotification);
    else
        presetCombo_.setSelectedId(processor_.getCurrentProgram() + 1, juce::dontSendNotification);
}

void HarmonicControlEditor::refreshUserPresets(int selectUserIndex)
{
    userPresets_ = harmonicui::PresetManager::scan(harmonicui::PresetManager::defaultDirectory());
    rebuildPresetCombo(selectUserIndex);
}

void HarmonicControlEditor::loadUserPreset(const juce::File& file)
{
    const auto state = harmonicui::PresetManager::load(file);
    if (!state.isValid())
        return;
    processor_.restoreParameterState(state);
    selectedUserPreset_ = file;
}

void HarmonicControlEditor::cyclePreset(int delta)
{
    const auto currentId = presetCombo_.getSelectedId();
    if (currentId <= 0)
        return;

    const int total = presetCombo_.getNumItems();
    int currentIndex = -1;
    for (int i = 0; i < total; ++i)
    {
        if (presetCombo_.getItemId(i) == currentId)
        {
            currentIndex = i;
            break;
        }
    }

    if (currentIndex >= 0)
    {
        const int nextIndex = (currentIndex + delta + total) % total;
        const auto nextId = presetCombo_.getItemId(nextIndex);
        if (nextId > 0)
            presetCombo_.setSelectedId(nextId);
    }
}

void HarmonicControlEditor::savePresetFlow()
{
    auto dir = harmonicui::PresetManager::defaultDirectory();
    dir.createDirectory();
    presetSaveChooser_ = std::make_unique<juce::FileChooser>("Save Harmonic Control preset",
        dir.getNonexistentChildFile("My Preset", ".xml"), "*.xml", true);
    auto safe = juce::Component::SafePointer<HarmonicControlEditor>(this);
    presetSaveChooser_->launchAsync(juce::FileBrowserComponent::saveMode
        | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
        [safe](const juce::FileChooser& chooser)
        {
            if (safe == nullptr) return;
            auto file = chooser.getResult();
            if (file == juce::File()) return;
            file = file.withFileExtension("xml");
            if (harmonicui::PresetManager::save(file, safe->processor_.parameters.copyState()))
            {
                safe->selectedUserPreset_ = file;
                safe->refreshUserPresets(-1);
                for (int i = 0; i < safe->userPresets_.size(); ++i)
                    if (safe->userPresets_.getReference(i) == file)
                        safe->presetCombo_.setSelectedId(1000 + i, juce::dontSendNotification);
            }
        });
}

void HarmonicControlEditor::switchSlot(bool toB)
{
    if (toB == currentIsB_)
        return;

    if (currentIsB_)
        slotBState_ = processor_.parameters.copyState();
    else
        slotAState_ = processor_.parameters.copyState();

    currentIsB_ = toB;
    processor_.parameters.replaceState(toB ? slotBState_ : slotAState_);

    abA_.setToggleState(!toB, juce::dontSendNotification);
    abB_.setToggleState(toB, juce::dontSendNotification);
}

void HarmonicControlEditor::copyToOtherSlot()
{
    if (currentIsB_)
        slotAState_ = processor_.parameters.copyState();
    else
        slotBState_ = processor_.parameters.copyState();
}
