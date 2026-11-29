#pragma once

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace harmonicui
{
struct VisageControl
{
    enum class Style { button, choice, knob, slider, toggle };
    enum class Area { header, routes, main, advanced, commands };

    std::string id, label, text;
    Style style = Style::button;
    Area area = Area::header;
    int group = 0;
    float value = 0.0f, defaultValue = 0.0f, step = 0.01f;
    bool enabled = true, selected = false, bipolar = false;
    bool operator==(const VisageControl&) const;

};

struct VisagePanel
{
    std::vector<VisageControl> controls;
    std::vector<std::string> groupNames;
    std::array<float, 48> probeX {}, probeY {};
    std::array<float, 9> harmonicDbfs {};
    float inputDb = -100.0f, outputDb = -100.0f, thd = 0.0f, evenRatio = 0.0f, oddRatio = 0.0f;
    int latency = 0, oversampling = 1;
    bool fir = false, guard = false, measured = false, dark = false, advanced = false, rms = false;
    bool orderEngine = false, thdAvailable = false;
    bool operator==(const VisagePanel&) const;
};

enum class VisageAction { click, begin, change, end, set };
struct VisageInput
{
    VisageAction action;
    std::string id;
    float value = 0.0f;
    int screenX = 0, screenY = 0;
};

struct VisageStatus
{
    enum class State { waiting, hardware, software, failed };
    State state = State::waiting;
    std::wstring adapter;
    unsigned frames = 0;
    double meanFrameMs = 0.0;
};

class HarmonicVisage
{
public:
    explicit HarmonicVisage(std::function<void(VisageInput)> receive);
    ~HarmonicVisage();
    bool attach(void* peer, int x, int y, int width, int height, float scale);
    void setBounds(int x, int y, int width, int height, float scale);
    void update(VisagePanel panel);
    void endGesture();
    VisageStatus status() const;
    void* nativeHandle() const;
    bool snapshot(const std::string& path, int width, int height);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace harmonicui
