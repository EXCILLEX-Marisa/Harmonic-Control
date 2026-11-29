#include <JuceHeader.h>

#include "harmonic_product/HarmonicControlEditor.h"
#include "harmonic_product/HarmonicControlProcessor.h"
#include "harmonic_product/ui/HarmonicTransferDisplay.h"
#include "harmonic_product/ui/HarmonicSpectrumDisplay.h"
#include "harmonic_product/ui/HarmonicMeterRail.h"
#include "harmonic_product/ui/HarmonicKnobCell.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string>

namespace
{
void require(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error("FAIL: " + message);
}

template <typename Type>
Type* findFirst(juce::Component& root)
{
    if (auto* typed = dynamic_cast<Type*>(&root))
        return typed;
    for (auto* child : root.getChildren())
        if (auto* found = findFirst<Type>(*child))
            return found;
    return nullptr;
}

template <typename Type>
void collectComponents(juce::Component& root, std::vector<Type*>& out)
{
    if (auto* typed = dynamic_cast<Type*>(&root))
        out.push_back(typed);
    for (auto* child : root.getChildren())
        collectComponents<Type>(*child, out);
}
} // namespace

int main()
{
    juce::ScopedJuceInitialiser_GUI gui;

    try
    {
        std::cout << "Testing HarmonicControlEditor UI Contract..." << std::endl;

        HarmonicControlAudioProcessor processor;
        processor.setRateAndBufferSizeDetails(48000.0, 256);
        processor.prepareToPlay(48000.0, 256);
        HarmonicControlEditor editor(processor);

        // 1. Initial size contract
        require(editor.getWidth() == 1200, "Default width must be 1200");
        require(editor.getHeight() == 780, "Default height must be 780");

        // 2. Transfer function strictly square geometry
        auto* transfer = findFirst<harmonicui::HarmonicTransferDisplay>(editor);
        require(transfer != nullptr, "HarmonicTransferDisplay must exist");
        require(std::abs(transfer->getWidth() - transfer->getHeight()) <= 1,
                "Transfer display must be square at default size: w="
                + std::to_string(transfer->getWidth()) + " h=" + std::to_string(transfer->getHeight()));

        // 3. Test square geometry across different sizes
        editor.setSize(900, 600);
        require(std::abs(transfer->getWidth() - transfer->getHeight()) <= 1,
                "Transfer display must be square at 900x600: w="
                + std::to_string(transfer->getWidth()) + " h=" + std::to_string(transfer->getHeight()));

        editor.setSize(1600, 1000);
        require(std::abs(transfer->getWidth() - transfer->getHeight()) <= 1,
                "Transfer display must be square at 1600x1000: w="
                + std::to_string(transfer->getWidth()) + " h=" + std::to_string(transfer->getHeight()));

        editor.setSize(1200, 780);

        // 4. Hero views presence
        auto* spectrum = findFirst<harmonicui::HarmonicSpectrumDisplay>(editor);
        require(spectrum != nullptr, "HarmonicSpectrumDisplay must exist");

        auto* rail = findFirst<harmonicui::HarmonicMeterRail>(editor);
        require(rail != nullptr, "HarmonicMeterRail must exist");
        require(rail->getWidth() == 132, "Meter rail must be 132px wide");

        // 5. Knob count check
        std::vector<harmonicui::HarmonicKnobCell*> knobs;
        collectComponents<harmonicui::HarmonicKnobCell>(editor, knobs);
        require(knobs.size() >= 8, "Must contain at least 8 master knobs");

        // Every mode has its own controls; advanced stays inside the smallest window.
        std::vector<juce::ComboBox*> combos;
        collectComponents<juce::ComboBox>(editor, combos);
        juce::ComboBox* mode = nullptr;
        for (auto* c : combos) if (c->getComponentID() == "hc_mode") mode = c;
        require(mode != nullptr, "Mode selector missing");
        std::vector<juce::TextButton*> buttons;
        collectComponents<juce::TextButton>(editor, buttons);
        juce::TextButton* advanced = nullptr;
        for (auto* b : buttons) if (b->getButtonText() == "ADVANCED") advanced = b;
        require(advanced != nullptr, "Advanced button missing");
        const auto outputDir = juce::SystemStats::getEnvironmentVariable("HC_UI_PREVIEW_DIR", {});
        harmonicui::HarmonicProbeAnalysis analyzer;
        for (int engine = 0; engine < 2; ++engine)
        {
            mode->setSelectedId(engine + 1, juce::sendNotificationSync);
            require(processor.parameters.getRawParameterValue("hc_mode")->load() == engine, "Mode selector not wired");
            analyzer.request(processor.parameters.copyState());
            harmonicui::HarmonicProbeResult probe;
            const auto deadline = juce::Time::getMillisecondCounter() + 15000;
            while (!analyzer.takeLatest(probe) && juce::Time::getMillisecondCounter() < deadline)
                juce::Thread::sleep(10);
            require(probe.valid, "Offline analysis did not complete");
            transfer->setProbe(probe);
            spectrum->setProbe(probe);
            for (const auto size : { juce::Point<int>(900,600), juce::Point<int>(1200,780), juce::Point<int>(1600,1000) })
                for (bool open : {false, true})
                {
                    advanced->setToggleState(open, juce::dontSendNotification);
                    advanced->onClick();
                    editor.setSize(size.x, size.y);
                    require(transfer->getWidth() == transfer->getHeight(), "Probe geometry not square");
                    for (auto* child : editor.getChildren())
                        if (child->isVisible() && child->getWidth() > 0 && child->getHeight() > 0
                            && dynamic_cast<juce::ResizableCornerComponent*>(child) == nullptr
                            && dynamic_cast<juce::ResizableBorderComponent*>(child) == nullptr)
                            require(editor.getLocalBounds().contains(child->getBounds()), "Visible child exceeds editor: " + child->getComponentID().toStdString());
                    if (outputDir.isNotEmpty())
                    {
                        const auto dir = juce::File(outputDir);
                        dir.createDirectory();
                        auto image = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.5f);
                        auto file = dir.getChildFile(juce::String(engine == 0 ? "hc_" : "rms_")
                            + juce::String(size.x) + "x" + juce::String(size.y) + (open ? "_drawer.png" : ".png"));
                        juce::FileOutputStream stream(file);
                        require(stream.openedOk() && juce::PNGImageFormat().writeImageToStream(image, stream), "PNG output failed");
                    }
                }
        }
        editor.setSize(1200,780);
        // 6. Offscreen paint smoke test
        juce::Image surface(juce::Image::ARGB, 1200, 780, true);
        juce::Graphics g(surface);
        editor.paintEntireComponent(g, false);
        std::cout << "Offscreen paint completed without crash." << std::endl;

        std::cout << "ROUND152_HC_UI_CONTRACT_OK" << std::endl;
        return 0;
    }
    catch (const std::exception& e)
    {
        std::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
}
