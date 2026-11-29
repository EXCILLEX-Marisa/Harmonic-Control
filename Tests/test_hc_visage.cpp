#include "harmonic_product/HarmonicControlEditor.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi.h>

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

extern "C" void hcVisagePresent(void*, bool, const wchar_t*, long);

namespace
{
using Clock = std::chrono::steady_clock;

void require(bool condition, const char* message)
{
    if (!condition) throw std::runtime_error(message);
}

void pump()
{
    MSG message {};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
    {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(4));
}

template <class Predicate>
bool waitFor(Predicate ready, int timeoutMs)
{
    const auto deadline = Clock::now() + std::chrono::milliseconds(timeoutMs);
    do
    {
        pump();
        if (ready()) return true;
    }
    while (Clock::now() < deadline);
    return false;
}

void set(HarmonicControlAudioProcessor& processor, const char* id, float raw)
{
    auto* parameter = processor.parameters.getParameter(id);
    require(parameter != nullptr, "Missing parameter");
    parameter->setValueNotifyingHost(parameter->convertTo0to1(raw));
}

float get(HarmonicControlAudioProcessor& processor, const char* id)
{
    return processor.parameters.getRawParameterValue(id)->load();
}

struct GestureTally final : juce::AudioProcessorParameter::Listener
{
    void parameterValueChanged(int, float) override { ++changes; }
    void parameterGestureChanged(int, bool active) override { active ? ++begins : ++ends; }
    int changes = 0, begins = 0, ends = 0;
};

void openWindow(juce::Component& root, HarmonicControlEditor& editor, int x = 48, int y = 80)
{
    root.setTopLeftPosition(x, y);
    root.setSize(editor.getWidth(), editor.getHeight());
    root.addAndMakeVisible(editor);
    root.addToDesktop(juce::ComponentPeer::windowHasTitleBar);
    root.setVisible(true);
}
}

struct HarmonicControlVisageTest
{
    static bool active(HarmonicControlEditor& editor)
    {
        return editor.visageIsActive_;
    }

    static void makeSnapshots(HarmonicControlAudioProcessor& processor, const juce::File& directory)
    {
        require(directory.createDirectory().wasOk(), "Snapshot directory");
        HarmonicControlEditor editor(processor);
        for (int mode = 0; mode < 2; ++mode)
        {
            set(processor, "hc_mode", static_cast<float>(mode));
            require(waitFor([&] { return editor.visageProbe_.valid && editor.visageProbe_.modeIndex == mode; }, 15000),
                    "Product probe did not return current mode");
            for (bool dark : { false, true })
                for (bool drawer : { false, true })
                {
                    editor.visageDark_ = dark;
                    editor.setAdvancedOpen(drawer);
                    for (auto size : { juce::Point<int>(900,600), juce::Point<int>(1200,780), juce::Point<int>(1600,1000) })
                    {
                        harmonicui::HarmonicVisage snapshot([](harmonicui::VisageInput) {});
                        snapshot.update(editor.makeVisagePanel());
                        const juce::String theme = dark ? "dark" : "light";
                        const auto output = directory.getChildFile(theme + (mode == 0 ? "_hc_" : "_rms_")
                            + juce::String(size.x) + "x" + juce::String(size.y)
                            + (drawer ? "_advanced.png" : ".png"));
                        require(snapshot.snapshot(output.getFullPathName().toStdString(), size.x, size.y), "Visage snapshot");
                        require(output.getSize() > 1000, "PNG is missing");
                    }
                }
        }
        set(processor, "hc_mode", 0.0f);
        set(processor, amplab::harmonicOrdersEnable, 1.0f);
        juce::AudioBuffer<float> idle(2,256);
        juce::MidiBuffer midi;
        idle.clear();
        processor.processBlock(idle,midi);
        require(waitFor([&] { return editor.visageProbe_.valid && editor.visageProbe_.harmonicCount == 10; }, 15000),
                "H1–H10 probe did not reach the editor");
        for (bool dark : { false,true })
        {
            editor.visageDark_ = dark;
            for (auto size : { juce::Point<int>(900,600),juce::Point<int>(1200,780),juce::Point<int>(1600,1000) })
            {
                harmonicui::HarmonicVisage snapshot([](harmonicui::VisageInput) {});
                snapshot.update(editor.makeVisagePanel());
                const auto output = directory.getChildFile(juce::String(dark ? "dark" : "light") + "_orders_"
                    + juce::String(size.x) + "x" + juce::String(size.y) + ".png");
                require(snapshot.snapshot(output.getFullPathName().toStdString(),size.x,size.y),"Order deck snapshot");
                require(output.getSize() > 1000,"Order deck PNG is missing");
            }
        }
        editor.showLab();
        auto* content = editor.labWindow_->getContentComponent();
        require(content != nullptr, "Missing DSP Lab content");
        for (auto* child : content->getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->getButtonText() == "Harmonics")
                button->triggerClick();
        require(waitFor([&]
        {
            for (auto* child : content->getChildren())
                if (auto* label = dynamic_cast<juce::Label*>(child); label != nullptr && label->getText() == "Harmonics")
                    return true;
            return false;
        },500),"DSP Lab Harmonics page did not open");
        const auto preview = content->createComponentSnapshot(content->getLocalBounds());
        juce::FileOutputStream stream(directory.getChildFile("lab_harmonics.png"));
        require(stream.openedOk() && juce::PNGImageFormat{}.writeImageToStream(preview,stream),"DSP Lab snapshot");
        editor.labWindow_.reset();
        set(processor, amplab::harmonicOrdersEnable, 0.0f);
        std::cout << "30 Visage snapshots\n";
    }

    static void run(HarmonicControlAudioProcessor& processor, const juce::File& output)
    {
        using harmonicui::VisageAction;
        juce::Component root;
        HarmonicControlEditor editor(processor);
        editor.visageRequested_ = true;
        editor.setSize(900, 600);
        openWindow(root, editor);
        require(waitFor([&] { return active(editor) || editor.visageFailed_; }, 5000), "No renderer status");
        std::cout << editor.visageDiagnostic_ << std::endl;
        require(active(editor), "Physical Direct3D adapter required");
        const auto first = editor.visage_->status();
        require(first.frames > 0 && !first.adapter.empty(), "Hardware present evidence missing");

        auto* drive = processor.parameters.getParameter("hc_drive_db");
        GestureTally gestures;
        drive->addListener(&gestures);
        editor.handleVisageInput({VisageAction::begin, "hc_drive_db"});
        editor.handleVisageInput({VisageAction::change, "hc_drive_db", 0.81f});
        editor.handleVisageInput({VisageAction::end, "hc_drive_db"});
        require(gestures.begins == 1 && gestures.ends == 1 && gestures.changes == 1, "Drag gesture mismatch");
        editor.handleVisageInput({VisageAction::begin, "hc_drive_db"});
        set(processor, "hc_mode", 1.0f);
        require(waitFor([&] { return editor.visageGesture_ == nullptr; }, 500), "Host mode change must close gesture");
        require(gestures.begins == 2 && gestures.ends == 2, "Mode change gesture mismatch");
        drive->removeListener(&gestures);
        set(processor, "hc_mode", 0.0f);
        require(waitFor([&] { return !editor.rmsMode_; }, 500), "Host harmonic mode did not reach the view");
        const auto nativeEditor = static_cast<HWND>(editor.visage_->nativeHandle());
        RECT client{};
        const auto initialContext = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        GetClientRect(nativeEditor, &client);
        if (initialContext != nullptr) SetThreadDpiAwarenessContext(initialContext);
        const auto click = MAKELPARAM(client.right/5, client.bottom*3/4);
        PostMessageW(nativeEditor, WM_LBUTTONDOWN, MK_LBUTTON, click);
        PostMessageW(nativeEditor, WM_LBUTTONUP, 0, click);
        waitFor([] { return false; }, 100);
        const auto beforeKey = drive->getValue();
        PostMessageW(nativeEditor, WM_KEYDOWN, VK_RIGHT, 1);
        PostMessageW(nativeEditor, WM_KEYUP, VK_RIGHT, 1);
        require(waitFor([&] { return drive->getValue() > beforeKey; }, 500), "Native focus or keyboard adjustment");
        set(processor, amplab::harmonicOrdersEnable, 1.0f);
        require(waitFor([&] { return editor.ordersMode_; }, 500), "Ten-order engine did not reach the view");
        require(editor.isVisageControlEnabled("hc_order_h1_amp")
                && editor.isVisageControlEnabled(amplab::orderPeakEnableId)
                && !editor.isVisageControlEnabled("hc_drive_db"),"Ten-order deck exposes legacy controls");
        editor.handleVisageInput({VisageAction::click,"lab"});
        require(editor.labWindow_ != nullptr && editor.labWindow_->isVisible(),"DSP Lab entry did not open");
        editor.labWindow_.reset();
        set(processor, amplab::harmonicOrdersEnable, 0.0f);
        require(waitFor([&] { return !editor.ordersMode_; }, 500), "Legacy engine did not return to the view");

        set(processor, "hc_drive_db", 8.0f);
        editor.switchSlot(true);
        set(processor, "hc_drive_db", -2.0f);
        editor.switchSlot(false);
        require(std::abs(get(processor, "hc_drive_db")-8.0f) < 0.011f, "Slot A");
        editor.copyToOtherSlot();
        editor.switchSlot(true);
        require(std::abs(get(processor, "hc_drive_db")-8.0f) < 0.011f, "Slot B copy");

        if (output != juce::File())
        {
            const auto preset = output.getChildFile("contract-preset.xml");
            require(output.createDirectory().wasOk()
                    && harmonicui::PresetManager::save(preset, processor.parameters.copyState()), "Preset save");
            set(processor, "hc_drive_db", -3.0f);
            editor.loadUserPreset(preset);
            require(std::abs(get(processor, "hc_drive_db")-8.0f) < 0.011f, "Preset restore");
        }

        LONG unscaledWidth = 0;
        for (float scale : { 1.0f, 1.25f, 1.5f, 2.0f })
        {
            editor.setScaleFactor(scale);
            root.setSize(juce::roundToInt(900.0f*scale), juce::roundToInt(600.0f*scale));
            LONG nativeWidth = 0;
            int target = 0;
            require(waitFor([&]
            {
                if (!active(editor)) return false;
                RECT bounds {}, host {};
                const auto native = static_cast<HWND>(editor.visage_->nativeHandle());
                const auto oldContext = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
                GetWindowRect(native, &bounds);
                GetWindowRect(GetParent(native), &host);
                if (oldContext != nullptr) SetThreadDpiAwarenessContext(oldContext);
                nativeWidth = bounds.right-bounds.left;
                target = host.right-host.left;
                if (scale == 1.0f) unscaledWidth = target;
                return std::abs(nativeWidth-target) <= 2 && std::abs(target-juce::roundToInt(unscaledWidth*scale)) <= 2;
            }, 1000) || (std::cerr << "Host zoom " << scale << ": " << nativeWidth << "/" << target << "\n", false),
            "Native child width at host zoom");
        }
        editor.setScaleFactor(1.0f);
        root.setSize(900,600);

        auto anotherProcessor = std::make_unique<HarmonicControlAudioProcessor>();
        juce::Component anotherRoot;
        HarmonicControlEditor another(*anotherProcessor);
        another.visageRequested_ = true;
        another.setSize(900,600);
        openWindow(anotherRoot, another, 1000, 85);
        require(waitFor([&] { return active(another); }, 5000), "Second Direct3D editor");
        require(editor.visage_->nativeHandle() != another.visage_->nativeHandle(), "Independent HWNDs");
        anotherRoot.setVisible(false);
        anotherRoot.removeFromDesktop();
        require(waitFor([&] { return !another.visage_; }, 1000), "Second editor detached");

        for (int i = 0; i < 20; ++i)
        {
            root.setVisible(false);
            root.removeFromDesktop();
            require(waitFor([&] { return !editor.visage_; }, 1000), "Reopen: old native view not released");
            openWindow(root, editor);
            require(waitFor([&] { return active(editor); }, 5000), "Reopen: hardware view not ready");
        }

        hcVisagePresent(editor.visage_->nativeHandle(), true, L"Test", DXGI_ERROR_DEVICE_REMOVED);
        require(waitFor([&] { return editor.visageFailed_ && !editor.visage_; }, 1000), "Present failure must fall back");
        require(editor.titleLabel_.getAlpha() == 1.0f, "JUCE view restored after failure");
        editor.visageFailed_ = false;
        require(waitFor([&] { return active(editor); }, 4000), "Hardware retry");
        hcVisagePresent(editor.visage_->nativeHandle(), false, L"Simulated WARP", S_OK);
        editor.updateVisage();
        require(editor.visageFailed_ && !editor.visage_, "Software renderer must fall back");
        std::cout << "Hardware present, host scaling 100/125/150/200, 20 reopens, two instances, "
                     "mouse and keyboard, gestures, A/B, simulated WARP and device failure passed\n";
    }

    static void benchmark(HarmonicControlAudioProcessor& processor, bool gpu)
    {
        juce::Component root;
        HarmonicControlEditor editor(processor);
        editor.visageRequested_ = gpu;
        openWindow(root, editor);
        if (gpu)
            require(waitFor([&] { return active(editor); }, 5000), "Benchmark requires Direct3D hardware");
        else
            waitFor([] { return false; }, 250);
        const auto initial = gpu ? editor.visage_->status().frames : 0u;
        const auto cpuTime = []
        {
            FILETIME creation, exit, kernel, user;
            GetProcessTimes(GetCurrentProcess(), &creation, &exit, &kernel, &user);
            const auto ticks = [](FILETIME time) { return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
            return static_cast<double>(ticks(kernel)+ticks(user)) / 10000000.0;
        };
        const auto start = Clock::now();
        const auto cpuStart = cpuTime();
        for (int i = 0; i < 320; ++i)
        {
            set(processor, "hc_drive_db", 5.0f+4.0f*std::sin(static_cast<float>(i)*0.09f));
            const auto deadline = start + std::chrono::milliseconds(25*(i+1));
            while (Clock::now() < deadline) pump();
        }
        const auto elapsed = std::chrono::duration<double>(Clock::now()-start).count();
        const auto frames = gpu ? editor.visage_->status().frames-initial : 0u;
        const auto cpu = cpuTime()-cpuStart;
        std::cout << "renderer=" << (gpu ? "visage" : "juce") << " workload_writes=320 wall_s=" << elapsed
                  << " cpu_s=" << cpu << " presents=" << frames
                  << " mean_present_interval_ms=" << (frames > 0 ? elapsed*1000.0/frames : 0.0) << '\n';
    }
};

int main(int argc, char* argv[])
{
    juce::ScopedJuceInitialiser_GUI gui;
    try
    {
        const auto output = argc > 1 ? juce::File(juce::String(argv[1])) : juce::File{};
        auto processor = std::make_unique<HarmonicControlAudioProcessor>();
        processor->setRateAndBufferSizeDetails(48000.0, 256);
        processor->prepareToPlay(48000.0, 256);
        if (argc == 3 && juce::String(argv[1]) == "--benchmark")
        {
            HarmonicControlVisageTest::benchmark(*processor, juce::String(argv[2]) == "visage");
            return 0;
        }
        if (output != juce::File())
            HarmonicControlVisageTest::makeSnapshots(*processor, output.getChildFile("snapshots"));
        HarmonicControlVisageTest::run(*processor, output);
        return 0;
    }
    catch (const std::exception& error)
    {
        std::cerr << error.what() << std::endl;
        return 1;
    }
}
