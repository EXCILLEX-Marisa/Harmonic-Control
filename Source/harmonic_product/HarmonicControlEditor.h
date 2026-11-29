#pragma once

#include <JuceHeader.h>

#include "../limiter_product/ui/LimiterLookAndFeel.h"
#include "../limiter_product/ui/Theme.h"
#include "HarmonicControlProcessor.h"
#include "Presets.h"
#include "ui/HarmonicKnobCell.h"
#include "ui/HarmonicMeterRail.h"
#include "ui/HarmonicSpectrumDisplay.h"
#include "ui/HarmonicTransferDisplay.h"
#include "ui/HarmonicProbeAnalysis.h"
#if HC_ENABLE_VISAGE
#include "ui/HarmonicVisage.h"
#endif

#include <array>
#include <memory>
#include <vector>

class HarmonicControlEditor final : public juce::AudioProcessorEditor,
                                    private juce::Timer
{
public:
    explicit HarmonicControlEditor(HarmonicControlAudioProcessor&);
    ~HarmonicControlEditor() override;

    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void timerCallback() override;

    void buildTopBar();
    void buildRouteBar();
    void buildHeroSection();
    void buildMasterKnobDeck();
    void buildToggleBar();
    void buildAdvancedDrawer();
    void buildRmsControls();
    void updateMode();
    void layoutDrawerContent();

    void setAdvancedOpen(bool open);
    void updateContextSensitivity();

    // Preset & A/B slots
    void rebuildPresetCombo(int selectUserIndex);
    void refreshUserPresets(int selectUserIndex);
    void loadUserPreset(const juce::File& file);
    void cyclePreset(int delta);
    void savePresetFlow();
    void switchSlot(bool toB);
    void copyToOtherSlot();
    void showPresetOptions(juce::PopupMenu::Options options);
    void showLab();
#if HC_ENABLE_VISAGE
    void initialiseVisagePreferences();
    void updateVisage();
    void detachVisage();
    void setVisageRequested(bool requested);
    void saveVisagePreferences() const;
    void handleVisageInput(harmonicui::VisageInput input);
    harmonicui::VisagePanel makeVisagePanel() const;
    bool isVisageControlEnabled(const juce::String& id) const;
    void endVisageGesture();
    void showVisageChoice(const harmonicui::VisageInput& input);

    friend struct HarmonicControlVisageTest;
    std::unique_ptr<harmonicui::HarmonicVisage> visage_;
    juce::RangedAudioParameter* visageGesture_ = nullptr;
    void* visagePeer_ = nullptr;
    harmonicui::HarmonicProbeResult visageProbe_;
    juce::String visageDiagnostic_;
    juce::uint32 visageOpenedAt_ = 0;
    bool visageRequested_ = true, visageDark_ = false;
    bool visageIsActive_ = false, visageFailed_ = false;
#endif

    HarmonicControlAudioProcessor& processor_;
    limiterui::LimiterLookAndFeel lookAndFeel_;
    juce::TooltipWindow tooltipWindow_ { this, 350 };

    // TopBar
    juce::Label titleLabel_;
    juce::Label subtitleLabel_;
    juce::Label statusLabel_;

    juce::TextButton abA_ { "A" };
    juce::TextButton abB_ { "B" };
    juce::TextButton copyButton_ { "COPY" };
    juce::ArrowButton presetPrev_ { "presetPrev", juce::MathConstants<float>::pi, limiterui::theme::muted };
    juce::ComboBox presetCombo_;
    juce::ArrowButton presetNext_ { "presetNext", 0.0f, limiterui::theme::muted };
    juce::TextButton saveButton_ { "SAVE" };
    juce::TextButton menuButton_ { "..." };

    juce::ValueTree baselineState_;
    juce::ValueTree slotAState_;
    juce::ValueTree slotBState_;
    bool currentIsB_ { false };
    juce::Array<juce::File> userPresets_;
    juce::File selectedUserPreset_;
    std::unique_ptr<juce::FileChooser> presetSaveChooser_;
    std::unique_ptr<juce::DialogWindow> labWindow_;

    // Route bar (5 buttons)
    std::array<std::unique_ptr<juce::TextButton>, 5> routeButtons_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::Listener> routeListener_;
    juce::ComboBox modeCombo_, rmsModelCombo_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> modeAttachment_, rmsModelAttachment_;
    juce::ComboBox orderEngineCombo_, orderTopologyCombo_, orderProtectionCombo_, orderQualityCombo_;
    std::array<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>,4> ordersRouteAttachments_;
    bool rmsMode_ { false };
    bool ordersMode_ { false };

    // Hero Section
    harmonicui::HarmonicTransferDisplay transferDisplay_;
    harmonicui::HarmonicSpectrumDisplay spectrumDisplay_;
    harmonicui::HarmonicMeterRail meterRail_;
    harmonicui::HarmonicProbeAnalysis probeAnalysis_;
    std::vector<float> probeParameters_;
    juce::uint32 probeChangedAt_ { 0 };
    bool probeRequestPending_ { false };

    // Master Knob Deck (8 knobs)
    std::vector<std::unique_ptr<harmonicui::HarmonicKnobCell>> masterKnobs_;
    std::vector<std::unique_ptr<harmonicui::HarmonicKnobCell>> ordersMasterKnobs_;
    std::vector<std::unique_ptr<harmonicui::HarmonicKnobCell>> rmsMasterKnobs_;
    juce::Viewport rmsViewport_;
    juce::Component rmsContent_;
    std::vector<std::unique_ptr<juce::Component>> rmsControls_;
    std::vector<std::unique_ptr<juce::Label>> rmsLabels_;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment>> rmsSliderAttachments_;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> rmsComboAttachments_;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> rmsButtonAttachments_;

    // Toggle Row
    juce::ToggleButton bypassButton_ { "BYPASS" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> bypassAttachment_;

    juce::ComboBox monitorCombo_;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> monitorAttachment_;

    juce::ToggleButton gainMatchButton_ { "GAIN MATCH" };
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> gainMatchAttachment_;

    juce::TextButton advancedButton_ { "ADVANCED" };
    juce::TextButton labButton_ { "DSP LAB" };
    bool drawerOpen_ { false };

    // Advanced Drawer
    juce::Viewport drawerViewport_;
    juce::Component drawerContent_;
    std::vector<std::unique_ptr<harmonicui::GroupPanel>> drawerPanels_;
    std::vector<std::unique_ptr<harmonicui::HarmonicKnobCell>> drawerKnobs_;
    std::vector<std::unique_ptr<juce::ComboBox>> drawerCombos_;
    std::vector<std::unique_ptr<juce::Label>> drawerComboLabels_;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment>> drawerComboAttachments_;
    std::vector<std::unique_ptr<juce::ToggleButton>> drawerToggles_;
    std::vector<std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment>> drawerToggleAttachments_;
    std::vector<int> knobGroups_, comboGroups_, toggleGroups_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HarmonicControlEditor)
};
