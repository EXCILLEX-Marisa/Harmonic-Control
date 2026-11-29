#include "HarmonicVisage.h"

#include <LimiterFonts.h>
#include <visage/app.h>
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <utility>

namespace
{
using Clock = std::chrono::steady_clock;
class ScopedPhysicalPixels
{
public:
    ScopedPhysicalPixels()
        : previous_(SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)) {}
    ~ScopedPhysicalPixels()
    {
        if (previous_ != nullptr)
            SetThreadDpiAwarenessContext(previous_);
    }
    ScopedPhysicalPixels(const ScopedPhysicalPixels&) = delete;
    ScopedPhysicalPixels& operator=(const ScopedPhysicalPixels&) = delete;

private:
    DPI_AWARENESS_CONTEXT previous_ = nullptr;
};

struct PresentRecord
{
    harmonicui::VisageStatus status;
    Clock::time_point first;
};

class PresentRecords
{
public:
    void update(void* window, bool hardware, const wchar_t* adapter, HRESULT result)
    {
        if (window == nullptr || (result != S_OK && SUCCEEDED(result)))
            return;
        const std::lock_guard lock(mutex);
        auto& record = records[window];
        auto& status = record.status;
        if (status.state == harmonicui::VisageStatus::State::failed)
            return;
        if (status.adapter.empty())
            status.adapter = adapter;
        if (FAILED(result))
        {
            status.state = harmonicui::VisageStatus::State::failed;
            return;
        }
        status.state = hardware ? harmonicui::VisageStatus::State::hardware
                                : harmonicui::VisageStatus::State::software;
        const auto now = Clock::now();
        if (status.frames++ == 0)
            record.first = now;
        if (status.frames > 1)
            status.meanFrameMs = std::chrono::duration<double, std::milli>(now - record.first).count()
                                / static_cast<double>(status.frames - 1);
    }

    harmonicui::VisageStatus read(void* window)
    {
        const std::lock_guard lock(mutex);
        const auto found = records.find(window);
        return found == records.end() ? harmonicui::VisageStatus{} : found->second.status;
    }

    void erase(void* window)
    {
        const std::lock_guard lock(mutex);
        records.erase(window);
    }

private:
    std::mutex mutex;
    std::unordered_map<void*, PresentRecord> records;
};

PresentRecords& presentRecords()
{
    static PresentRecords store;
    return store;
}
}

extern "C" void hcVisagePresent(void* window, bool hardware, const wchar_t* adapter, long result)
{
    presentRecords().update(window, hardware, adapter, result);
}

namespace harmonicui
{
bool VisageControl::operator==(const VisageControl&) const = default;
bool VisagePanel::operator==(const VisagePanel&) const = default;

namespace
{
using Style = VisageControl::Style;
using Area = VisageControl::Area;
using Color = std::uint32_t;

constexpr Color screen = 0xff172123, screenEdge = 0xff394648, grid = 0xff334043;
constexpr Color screenText = 0xffe7efec, screenMuted = 0xffa7b8b6;
constexpr Color signal = 0xff72dbc4, secondarySignal = 0xffa8b7dd, guardColor = 0xffffbc65;
constexpr float margin = 16.0f, gap = 10.0f;
constexpr float pi = 3.14159265358979323846f;

struct Palette
{
    Color background, surface, well, line, ink, muted, accent, selected;
};

constexpr Palette light { 0xffe8e4dc, 0xfff5f1e8, 0xffded9cf, 0xffbfb9ae,
                          0xff233035, 0xff526063, 0xff006859, 0xffd4ede3 };
constexpr Palette dark { 0xff24292b, 0xff303739, 0xff1e2628, 0xff465253,
                         0xffedf3f0, 0xffadbbba, signal, 0xff214944 };

struct Box
{
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    bool contains(float px, float py) const { return px >= x && px < right() && py >= y && py < bottom(); }
};

std::string decimal(float value, int digits = 1)
{
    char buffer[32] {};
    std::snprintf(buffer, sizeof(buffer), "%.*f", digits, static_cast<double>(value));
    return buffer;
}

class Paint
{
public:
    Paint(visage::Canvas& canvas, float scale, std::unordered_map<int, visage::Font>& fonts)
        : c(canvas), k(scale), fonts_(fonts) {}

    void fill(Box b, Color color, float radius = 0.0f)
    {
        c.setColor(color);
        if (radius > 0.0f)
            c.roundedRectangle(k*b.x, k*b.y, k*b.w, k*b.h, k*radius);
        else
            c.rectangle(k*b.x, k*b.y, k*b.w, k*b.h);
    }

    void outline(Box b, Color color, float radius = 5.0f)
    {
        c.setColor(color);
        c.roundedRectangleBorder(k*b.x, k*b.y, k*b.w, k*b.h, k*radius, k);
    }

    void text(const std::string& s, Box b, Color color, int size = 12, bool bold = false,
              visage::Font::Justification align = visage::Font::kLeft)
    {
        if (b.w <= 0 || b.h <= 0 || s.empty())
            return;
        const int pixels = std::max(1, static_cast<int>(std::lround(static_cast<float>(size) * k)));
        const int key = pixels * 2 + (bold ? 1 : 0);
        auto it = fonts_.find(key);
        if (it == fonts_.end())
        {
            const auto* data = reinterpret_cast<const unsigned char*>(
                bold ? LimiterFonts::InterSemiBold_otf : LimiterFonts::InterRegular_otf);
            const auto bytes = bold ? LimiterFonts::InterSemiBold_otfSize : LimiterFonts::InterRegular_otfSize;
            it = fonts_.emplace(key, visage::Font(static_cast<float>(pixels), data, bytes)).first;
        }
        visage::String label(s);
        if (it->second.stringWidth(label.toUtf32()) > b.w * k)
        {
            auto chars = label.toUtf32();
            while (!chars.empty())
            {
                chars.pop_back();
                label = visage::String(chars + U"\u2026");
                if (it->second.stringWidth(label.toUtf32()) <= b.w * k)
                    break;
            }
        }
        c.setColor(color);
        c.text(label, it->second, align, k*b.x, k*b.y, k*b.w, k*b.h);
    }

    void line(float x, float y, float x2, float y2, Color color, float size = 1.0f)
    {
        c.setColor(color);
        visage::Path path;
        const float left = std::min(x, x2) - size, top = std::min(y, y2) - size;
        path.moveTo((x-left)*k, (y-top)*k);
        path.lineTo((x2-left)*k, (y2-top)*k);
        c.stroke(path, left*k, top*k, (std::abs(x-x2)+2*size)*k, (std::abs(y-y2)+2*size)*k, size*k);
    }

    void circle(float x, float y, float radius, Color color)
    {
        c.setColor(color);
        c.circle((x-radius)*k, (y-radius)*k, 2*radius*k);
    }

    void arc(float cx, float cy, float radius, float start, float end, Color color, float size)
    {
        if (std::abs(end - start) < 0.001f)
            return;
        visage::Path path;
        const float boxRadius = radius + 2*size;
        for (int i = 0; i <= 24; ++i)
        {
            const auto angle = start + (end-start)*static_cast<float>(i)/24.0f;
            const auto x = k*(boxRadius + radius*std::sin(angle)), y = k*(boxRadius - radius*std::cos(angle));
            if (i == 0) path.moveTo(x,y);
            else path.lineTo(x,y);
        }
        c.setColor(color);
        c.stroke(path, k*(cx-boxRadius), k*(cy-boxRadius), 2*boxRadius*k, 2*boxRadius*k, size*k);
    }

    visage::Canvas& c;
    float k;

private:
    std::unordered_map<int, visage::Font>& fonts_;
};

struct Item { std::size_t index; Box box; };
struct Group { std::string title; Box box; };

class PanelFrame final : public visage::Frame
{
public:
    explicit PanelFrame(std::function<void(VisageInput)> callback) : receive_(std::move(callback))
    {
        setAcceptsKeystrokes(true);
    }

    void setPanel(VisagePanel panel)
    {
        if (panel == panel_)
            return;
        if (panel_.rms != panel.rms || panel_.orderEngine != panel.orderEngine || panel_.advanced != panel.advanced)
        {
            scroll_ = 0;
            endGesture();
        }
        panel_ = std::move(panel);
        layout();
        if (!gesture_.empty())
        {
            const auto found = std::find_if(items_.begin(), items_.end(), [this](const Item& item)
            {
                const auto& control = panel_.controls[item.index];
                return control.id == gesture_ && control.enabled;
            });
            if (found == items_.end()) endGesture();
        }
        redraw();
    }

    void setLogicalSize(float w, float h)
    {
        logicalW_ = w;
        logicalH_ = h;
        layout();
        redraw();
    }

    void resized() override { layout(); }

    void draw(visage::Canvas& canvas) override
    {
        if (width() < 1.0f || height() < 1.0f)
            return;
        const auto& p = panel_.dark ? dark : light;
        Paint paint(canvas, scale(), fonts_);
        paint.fill({0, 0, logicalW_, logicalH_}, p.background);
        paint.text("HARMONIC CONTROL", {margin, 12, 222, 26}, p.ink, 19, true);
        paint.text("MIAWY RESEARCH", {margin, 38, 190, 14}, p.muted, 10, true);
        paint.fill({margin, 61, logicalW_-2*margin, 1}, p.line);
        paint.fill(analysis_, screen, 8);
        paint.outline(analysis_, screenEdge, 8);
        drawAnalysis(paint);
        paint.fill(deck_, p.surface, 7);
        paint.outline(deck_, p.line, 7);
        if (panel_.advanced)
        {
            paint.fill(drawer_, p.well, 7);
            paint.outline(drawer_, p.line, 7);
            for (const auto& group : groups_)
                paint.text(group.title, group.box, p.muted, 10, true);
            if (scrollMax_ > 0)
            {
                const float span = drawer_.h - 16, thumb = std::max(20.0f, span*drawer_.h/(drawer_.h+scrollMax_));
                paint.fill({drawer_.right()-8, drawer_.y+8, 3, span}, p.line, 2);
                paint.fill({drawer_.right()-8, drawer_.y+8+(span-thumb)*scroll_/scrollMax_, 3, thumb}, p.accent, 2);
            }
        }
        for (const auto& item : items_)
            drawControl(paint, p, panel_.controls[item.index], item.box);
    }

    void endGesture()
    {
        if (gesture_.empty())
            return;
        receive_({VisageAction::end, std::exchange(gesture_, {})});
    }

    void focusChanged(bool focused, bool) override
    {
        hasFocus_ = focused;
        if (!focused) endGesture();
        redraw();
    }

    void mouseDown(const visage::MouseEvent& e) override
    {
        if (!e.isLeftButton())
            return;
        const auto point = e.position;
        if (panel_.advanced && scrollMax_ > 0.0f && drawer_.contains(point.x/scale(), point.y/scale())
            && point.x/scale() > drawer_.right()-14)
        {
            scrolling_ = true;
            seekScroll(point.y/scale());
            return;
        }
        const auto* item = hit(e);
        if (!item)
            return;
        const auto& control = panel_.controls[item->index];
        focused_ = control.id;
        requestKeyboardFocus();
        if (!control.enabled)
            return;
        if (continuous(control))
        {
            endGesture();
            if (e.repeatClickCount() >= 2)
                emit(VisageAction::set, control, control.defaultValue);
            else
            {
                gesture_ = control.id;
                dragY_ = e.position.y/scale();
                dragValue_ = control.value;
                emit(VisageAction::begin, control);
            }
        }
        else
            pressed_ = control.id;
        redraw();
    }

    void mouseUp(const visage::MouseEvent& e) override
    {
        scrolling_ = false;
        endGesture();
        const auto pressed = std::exchange(pressed_, {});
        const auto* item = hit(e);
        if (!e.isCancelled() && item && !pressed.empty())
        {
            const auto& control = panel_.controls[item->index];
            if (control.id == pressed && control.enabled)
                activate(control, item->box);
        }
    }

    void mouseDrag(const visage::MouseEvent& e) override
    {
        if (e.isCancelled())
        {
            scrolling_ = false;
            endGesture();
            return;
        }
        if (scrolling_)
        {
            seekScroll(e.position.y/scale());
            return;
        }
        if (!gesture_.empty())
        {
            const float y = e.position.y/scale();
            dragValue_ = std::clamp(dragValue_ + (dragY_-y)/(e.isShiftDown() ? 740.0f : 145.0f), 0.0f, 1.0f);
            dragY_ = y;
            receive_({VisageAction::change, gesture_, dragValue_});
        }
    }

    bool mouseWheel(const visage::MouseEvent& e) override
    {
        const auto pt = e.position;
        if (panel_.advanced && drawer_.contains(pt.x/scale(), pt.y/scale()))
        {
            scroll_ = std::clamp(scroll_ - (e.wheel_delta_y != 0.0f ? e.wheel_delta_y : e.precise_wheel_delta_y)*74.0f, 0.0f, scrollMax_);
            layout();
            redraw();
            return true;
        }
        const auto* item = hit(e);
        if (item)
        {
            const auto& control = panel_.controls[item->index];
            if (continuous(control) && control.enabled && e.wheel_delta_y != 0.0f)
            {
                emit(VisageAction::set, control, control.value + (e.wheel_delta_y > 0 ? control.step : -control.step));
                return true;
            }
        }
        return false;
    }

    bool keyPress(const visage::KeyEvent& e) override
    {
        using Key = visage::KeyCode;
        if (e.isMainModifier() || e.isAltDown())
            return false;
        if (panel_.advanced && (e.keyCode() == Key::PageUp || e.keyCode() == Key::PageDown))
        {
            const auto direction = e.keyCode() == Key::PageUp ? -1.0f : 1.0f;
            scroll_ = std::clamp(scroll_ + direction*(drawer_.h-52.0f), 0.0f, scrollMax_);
            layout();
            redraw();
            return true;
        }
        auto current = std::find_if(items_.begin(), items_.end(),
            [this](const Item& item) { return panel_.controls[item.index].id == focused_; });
        if (e.keyCode() == Key::Tab)
        {
            if (items_.empty()) return false;
            const int direction = e.isShiftDown() ? -1 : 1;
            int index = current == items_.end() ? (direction == 1 ? -1 : 0)
                                               : static_cast<int>(current-items_.begin());
            const int count = static_cast<int>(items_.size());
            for (int i = 0; i < count; ++i)
            {
                index = (index+count+direction)%count;
                const auto& control = panel_.controls[items_[static_cast<std::size_t>(index)].index];
                if (control.enabled) { focused_ = control.id; redraw(); return true; }
            }
            return false;
        }
        if (current == items_.end()) return false;
        const auto& control = panel_.controls[current->index];
        if (!control.enabled) return false;
        switch (e.keyCode())
        {
            case Key::Return: case Key::Space:
                if (continuous(control))
                    emit(VisageAction::set, control, control.defaultValue);
                else
                    activate(control, current->box);
                return true;
            case Key::Up: case Key::Right: case Key::Down: case Key::Left:
                if (continuous(control))
                {
                    const float direction = e.keyCode() == Key::Up || e.keyCode() == Key::Right ? 1.0f : -1.0f;
                    emit(VisageAction::set, control, control.value + direction*control.step);
                    return true;
                }
                return false;
            default: return false;
        }
    }

private:
    static bool continuous(const VisageControl& item) { return item.style == Style::knob || item.style == Style::slider; }

    float scale() const { return std::max(0.01f, width()/logicalW_); }

    void seekScroll(float y)
    {
        scroll_ = std::clamp((y-drawer_.y-9)/(drawer_.h-18), 0.0f, 1.0f) * scrollMax_;
        layout();
        redraw();
    }

    void emit(VisageAction action, const VisageControl& control, float value = 0.0f)
    {
        receive_({action, control.id, std::clamp(value, 0.0f, 1.0f)});
    }

    void activate(const VisageControl& control, Box b)
    {
        POINT anchor{ static_cast<LONG>(b.x*scale()), static_cast<LONG>(b.bottom()*scale()) };
        if (window_)
        {
            const ScopedPhysicalPixels pixels;
            ClientToScreen(window_, &anchor);
        }
        receive_({VisageAction::click, control.id, 0.0f, anchor.x, anchor.y});
    }

    const Item* hit(const visage::MouseEvent& e) const
    {
        const auto pt = e.position;
        const auto found = std::find_if(items_.cbegin(), items_.cend(),
            [&](const Item& item) { return item.box.contains(pt.x/scale(), pt.y/scale()); });
        return found == items_.cend() ? nullptr : &*found;
    }

    std::vector<std::size_t> controls(Area area, int group = -1) const
    {
        std::vector<std::size_t> result;
        for (std::size_t i = 0; i < panel_.controls.size(); ++i)
        {
            const auto& control = panel_.controls[i];
            if (control.area == area && (group < 0 || control.group == group))
                result.push_back(i);
        }
        return result;
    }

    void row(Area area, Box b)
    {
        const auto indices = controls(area);
        if (indices.empty()) return;
        const float unit = (b.w - gap*static_cast<float>(indices.size()-1))/static_cast<float>(indices.size());
        for (auto i : indices)
        {
            items_.push_back({i, {b.x, b.y, unit, b.h}});
            b.x += unit + gap;
        }
    }

    void layout()
    {
        items_.clear();
        groups_.clear();
        const float w = logicalW_ - 2*margin;
        const auto header = controls(Area::header);
        const auto headerWidth = [this](std::size_t index)
        {
            const auto& id = panel_.controls[index].id;
            if (id == "hc_mode") return 119.0f;
            if (id == "preset") return std::min(238.0f,logicalW_-706.0f);
            if (id == "copy" || id == "save") return 58.0f;
            if (id == "prev" || id == "next") return 30.0f;
            return 39.0f;
        };
        float x = logicalW_-margin+6;
        for (auto i : header)
            x -= headerWidth(i)+6;
        for (auto i : header)
        {
            const auto width = headerWidth(i);
            items_.push_back({i, {x, 20, width, 30}});
            x += width + 6;
        }
        const float routeY = 73, heroY = 118;
        row(Area::routes, {margin, routeY, w, 33});
        const float commandY = logicalH_ - margin - (panel_.advanced ? std::clamp(logicalH_*0.24f, 138.0f, 315.0f) + gap : 0.0f) - 32;
        const float deckH = panel_.advanced ? 91.0f : 123.0f;
        deck_ = {margin, commandY-gap-deckH, w, deckH};
        analysis_ = {margin, heroY, w, deck_.y-heroY-gap};
        row(Area::main, {deck_.x+8, deck_.y+5, deck_.w-16, deck_.h-10});
        row(Area::commands, {margin, commandY, w, 32});
        drawer_ = {margin, commandY+32+gap, w, logicalH_-margin-commandY-32-gap};
        if (!panel_.advanced)
            return;

        const int columns = logicalW_ < 1100 ? 3 : 4;
        const float columnW = (w - 29.0f - gap*static_cast<float>(columns-1))/static_cast<float>(columns);
        float contentY = 12;
        for (std::size_t group = 0; group < panel_.groupNames.size(); ++group)
        {
            const auto indices = controls(Area::advanced, static_cast<int>(group));
            if (indices.empty()) continue;
            const float headingY = drawer_.y + contentY - scroll_;
            if (headingY >= drawer_.y+4 && headingY+20 <= drawer_.bottom()-4)
                groups_.push_back({panel_.groupNames[group], {drawer_.x+10, headingY, drawer_.w-28, 20}});
            contentY += 25;
            for (std::size_t i = 0; i < indices.size(); ++i)
            {
                const auto rowIndex = static_cast<int>(i)/columns, col = static_cast<int>(i)%columns;
                const float y = drawer_.y+contentY+static_cast<float>(rowIndex)*50-scroll_;
                if (y >= drawer_.y+4 && y+44 <= drawer_.bottom()-4)
                    items_.push_back({indices[i], {drawer_.x+10+static_cast<float>(col)*(columnW+gap), y, columnW, 44}});
            }
            contentY += std::ceil(static_cast<float>(indices.size())/static_cast<float>(columns))*50 + 8;
        }
        scrollMax_ = std::max(0.0f, contentY + 4 - drawer_.h);
        if (scroll_ > scrollMax_) { scroll_ = scrollMax_; layout(); }
    }

    void drawControl(Paint& paint, const Palette& p, const VisageControl& control, Box b) const
    {
        const bool focus = hasFocus_ && control.id == focused_;
        const Color ink = control.enabled ? p.ink : p.muted;
        if (control.style == Style::knob)
        {
            const float cx = b.x+b.w*0.5f, cy = b.y+b.h*0.37f;
            const float r = std::min(std::min(26.0f, b.w*0.26f), b.h*0.24f);
            for (int i = 0; i <= 10; ++i)
            {
                const float a = -2.36f+4.72f*static_cast<float>(i)/10.0f;
                paint.line(cx+(r+8)*std::sin(a), cy-(r+8)*std::cos(a),
                           cx+(r+11)*std::sin(a), cy-(r+11)*std::cos(a), p.line);
            }
            paint.circle(cx,cy,r,p.well);
            paint.circle(cx,cy,r-2,p.background);
            paint.arc(cx,cy,r+3,-2.36f,2.36f,p.line,2.2f);
            const float angle = -2.36f+4.72f*control.value;
            const float origin = control.bipolar ? -2.36f+4.72f*control.defaultValue : -2.36f;
            paint.arc(cx,cy,r+3,origin,angle,p.accent,2.5f);
            paint.line(cx+(r-12)*std::sin(angle),cy-(r-12)*std::cos(angle),
                       cx+(r-4)*std::sin(angle),cy-(r-4)*std::cos(angle),p.ink,2.0f);
            paint.text(control.text,{b.x+2,b.bottom()-35,b.w-4,18},ink,13,true,visage::Font::kCenter);
            paint.text(control.label,{b.x+2,b.bottom()-17,b.w-4,15},p.muted,10,true,visage::Font::kCenter);
        }
        else
        {
            paint.fill(b, control.selected ? p.selected : (control.enabled ? p.surface : p.well), 5);
            paint.outline(b, control.selected ? p.accent : p.line);
            const bool advanced = control.area == Area::advanced;
            if (advanced)
            {
                paint.text(control.label,{b.x+8,b.y+3,b.w-16,16},p.muted,10,true);
                paint.text(control.text,{b.x+8,b.y+20,b.w-16,18},ink,12,true);
            }
            else if (control.style == Style::choice && control.area == Area::routes)
            {
                paint.text(control.label,{b.x+10,b.y+2,b.w-32,12},p.muted,9,true);
                paint.text(control.text,{b.x+10,b.y+14,b.w-32,16},ink,12,true);
                const auto x = b.right()-14;
                const auto y = b.y+b.h*0.5f;
                paint.line(x-4,y-2,x,y+2,p.muted);
                paint.line(x,y+2,x+4,y-2,p.muted);
            }
            else
                paint.text(control.text.empty() ? control.label : control.text,
                           {b.x+5,b.y+2,b.w-10,b.h-4},ink,12,true,visage::Font::kCenter);
            if (control.style == Style::slider)
            {
                paint.fill({b.x+8,b.bottom()-5,b.w-16,2},p.line);
                if (control.enabled && control.value > 0)
                    paint.fill({b.x+8,b.bottom()-5,(b.w-16)*control.value,2},p.accent);
            }
        }
        if (focus)
            paint.outline({b.x+1,b.y+1,b.w-2,b.h-2},p.accent);
    }

    void drawAnalysis(Paint& p) const
    {
        const Box a = analysis_;
        const float square = std::max(18.0f, std::min(a.h-65.0f, a.w*0.26f));
        const float transferW = std::max(square+66.0f, a.w*0.27f);
        const float meterW = 133;
        const float chartX = a.x + transferW;
        const float chartW = a.w-transferW-meterW;
        p.text("TRANSFER", {a.x+16,a.y+7,150,20},screenText,12,true);
        p.text("HARMONICS", {chartX+16,a.y+7,146,20},screenText,12,true);
        p.text("1 kHz  /  0.25 FS PEAK  /  OFFLINE PROBE", {chartX+16,a.y+26,chartW-28,16},screenMuted,10);
        p.line(chartX,a.y+10,chartX,a.bottom()-10,screenEdge);
        p.line(chartX+chartW,a.y+10,chartX+chartW,a.bottom()-10,screenEdge);
        const Box plot { a.x+(transferW-square)*0.5f, a.y+35+(a.h-65-square)*0.5f, square, square };
        for (int i = 0; i < 5; ++i)
        {
            const float fraction = static_cast<float>(i)/4.0f;
            p.line(plot.x+plot.w*fraction,plot.y,plot.x+plot.w*fraction,plot.bottom(),grid);
            p.line(plot.x,plot.y+plot.h*fraction,plot.right(),plot.y+plot.h*fraction,grid);
        }
        p.line(plot.x,plot.bottom(),plot.right(),plot.y,screenMuted,0.75f);
        if (panel_.measured)
        {
            float extent = 0.3f;
            for (std::size_t i = 0; i < panel_.probeX.size(); ++i)
                extent = std::max(extent,1.1f*std::max(std::abs(panel_.probeX[i]),std::abs(panel_.probeY[i])));
            const float k = p.k, centre = plot.w*0.5f, factor = centre/extent;
            visage::Path path;
            for (std::size_t i = 0; i <= panel_.probeX.size(); ++i)
            {
                const auto j = i%panel_.probeX.size();
                const float x = (centre+panel_.probeX[j]*factor)*k;
                const float y = (centre-panel_.probeY[j]*factor)*k;
                if (i == 0) path.moveTo(x,y); else path.lineTo(x,y);
            }
            p.c.setColor(signal);
            p.c.stroke(path,k*plot.x,k*plot.y,k*plot.w,k*plot.h,1.7f*k);
            p.text("-"+decimal(extent,2),{plot.x,plot.bottom()+1,44,14},screenMuted,9);
            p.text("+"+decimal(extent,2),{plot.right()-43,plot.bottom()+1,43,14},screenMuted,9,false,visage::Font::kRight);
        }
        else
            p.text("Measuring",plot,screenMuted,11,false,visage::Font::kCenter);
        p.text("X INPUT  /  Y OUTPUT (FS)",{a.x+12,a.bottom()-15,transferW-24,12},screenMuted,9,false,visage::Font::kCenter);

        const Box spectrum { chartX+47, a.y+54, chartW-62, a.h-95 };
        for (int db = 0; db >= -120; db -= (spectrum.h >= 110 ? 30 : 60))
        {
            const float y = spectrum.y-spectrum.h*static_cast<float>(db)/120.0f;
            p.line(spectrum.x,y,spectrum.right(),y,grid);
            p.text(std::to_string(db),{chartX+8,y-6,32,12},screenMuted,9,false,visage::Font::kRight);
        }
        const auto bars = panel_.orderEngine ? std::size_t{9} : std::size_t{8};
        const float step = spectrum.w/static_cast<float>(bars);
        for (std::size_t i = 0; i < bars; ++i)
        {
            const float x = spectrum.x+static_cast<float>(i)*step;
            const auto color = i%2 == 0 ? signal : secondarySignal;
            const float db = panel_.harmonicDbfs[i];
            const float h = panel_.measured ? std::clamp((db+120)/120,0.0f,1.0f)*spectrum.h : 0.0f;
            if (h > 0) p.fill({x+step*0.25f,spectrum.bottom()-h,step*0.50f,h},color,2);
            p.text("H"+std::to_string(i+2),{x,spectrum.bottom()+4,step,14},color,10,true,visage::Font::kCenter);
        }
        const auto thd = panel_.thdAvailable ? decimal(panel_.thd,3) + "%" : std::string("—");
        const auto stats = panel_.measured ? "THD " + thd + "    EVEN " + decimal(panel_.evenRatio*100) +
                                           "%    ODD " + decimal(panel_.oddRatio*100) + "%" : "Measuring";
        p.text(stats,{chartX+16,a.bottom()-19,chartW-30,15},screenText,10,true);
        const float meterX = a.right()-meterW+12;
        p.text("LEVEL  dBFS",{meterX,a.y+7,meterW-23,20},screenText,12,true);
        for (int i = 0; i < 2; ++i)
        {
            const float y = a.y+34+static_cast<float>(i)*36;
            const float db = i == 0 ? panel_.inputDb : panel_.outputDb;
            p.text(i == 0 ? "IN" : "OUT",{meterX,y,36,16},screenMuted,10,true);
            p.text(db <= -99 ? "-inf" : decimal(db), {meterX+39,y,68,16},screenText,11,true,visage::Font::kRight);
            p.fill({meterX,y+19,107,5},grid,2);
            const float fraction = std::clamp((db+60)/60,0.0f,1.0f);
            if (fraction > 0) p.fill({meterX,y+19,107*fraction,5},signal,2);
        }
        p.text("PDC "+std::to_string(panel_.latency)+"  /  "+std::to_string(panel_.oversampling)+"x "+(panel_.fir ? "FIR" : "IIR"),
               {meterX,a.bottom()-36,meterW-18,14},screenMuted,10);
        p.circle(meterX+3,a.bottom()-13,2.75f,panel_.guard ? guardColor : grid);
        p.text("GUARD", {meterX+12,a.bottom()-20,meterW-28,14},panel_.guard ? guardColor : screenMuted,10,true);
    }

public:
    HWND window_ = nullptr;

private:
    VisagePanel panel_;
    std::function<void(VisageInput)> receive_;
    std::unordered_map<int, visage::Font> fonts_;
    std::vector<Item> items_;
    std::vector<Group> groups_;
    Box analysis_, deck_, drawer_;
    std::string focused_, pressed_, gesture_;
    float scroll_ = 0, scrollMax_ = 0, logicalW_ = 1200, logicalH_ = 780, dragY_ = 0, dragValue_ = 0;
    bool hasFocus_ = false, scrolling_ = false;
};
}

struct HarmonicVisage::Impl
{
    explicit Impl(std::function<void(VisageInput)> receive) : frame(std::move(receive)) {}
    ~Impl()
    {
        frame.endGesture();
        if (window)
        {
            window->removeChild(&frame);
            window->close();
        }
        presentRecords().erase(frame.window_);
        if (container != nullptr)
            DestroyWindow(container);
    }

    HWND container = nullptr;
    PanelFrame frame;
    std::unique_ptr<visage::ApplicationWindow> window;
    int x = 0, y = 0, w = 0, h = 0;
    float scale = 0;
};

HarmonicVisage::HarmonicVisage(std::function<void(VisageInput)> receive)
    : impl_(std::make_unique<Impl>(std::move(receive))) {}
HarmonicVisage::~HarmonicVisage() = default;

bool HarmonicVisage::attach(void* peer, int x, int y, int width, int height, float scale)
{
    auto& d = *impl_;
    d.container = CreateWindowExW(0,L"STATIC",L"",WS_CHILD|WS_VISIBLE|WS_CLIPCHILDREN|WS_CLIPSIBLINGS,
                                  x,y,width,height,static_cast<HWND>(peer),nullptr,GetModuleHandleW(nullptr),nullptr);
    if (d.container == nullptr)
        return false;
    d.window = std::make_unique<visage::ApplicationWindow>();
    d.window->show(visage::Dimension::nativePixels(static_cast<float>(width)),
                   visage::Dimension::nativePixels(static_cast<float>(height)),d.container);
    if (!d.window->isShowing() || d.window->window() == nullptr)
        return false;
    d.frame.window_ = static_cast<HWND>(d.window->window()->nativeHandle());
    d.window->addChild(&d.frame);
    d.window->onResize() += [&d] { d.frame.setBounds(d.window->localBounds()); };
    setBounds(x,y,width,height,scale);
    d.frame.setBounds(d.window->localBounds());
    return true;
}

void HarmonicVisage::setBounds(int x, int y, int width, int height, float scale)
{
    auto& d = *impl_;
    if (!d.container || width <= 0 || height <= 0 || scale <= 0)
        return;
    if (x == d.x && y == d.y && width == d.w && height == d.h && scale == d.scale)
        return;
    d.x = x; d.y = y; d.w = width; d.h = height; d.scale = scale;
    SetWindowPos(d.container, nullptr, x, y, width, height, SWP_NOACTIVATE|SWP_NOZORDER);
    {
        // Visage's setNativeWindowDimensionsFromHost updates the render
        // dimensions. Resize the Win32 child itself too. The HWND can inherit
        // a different awareness context from the JUCE peer.
        const ScopedPhysicalPixels pixels;
        RECT physical{};
        if (GetWindowRect(d.container, &physical))
        {
            const int physicalWidth = physical.right - physical.left;
            const int physicalHeight = physical.bottom - physical.top;
            SetWindowPos(d.frame.window_, nullptr, 0, 0, physicalWidth, physicalHeight, SWP_NOACTIVATE|SWP_NOZORDER);
            d.window->setNativeWindowDimensionsFromHost(physicalWidth,physicalHeight);
        }
    }
    d.frame.setLogicalSize(static_cast<float>(width)/scale,static_cast<float>(height)/scale);
}

void HarmonicVisage::update(VisagePanel panel) { impl_->frame.setPanel(std::move(panel)); }
void HarmonicVisage::endGesture() { impl_->frame.endGesture(); }
VisageStatus HarmonicVisage::status() const { return presentRecords().read(impl_->frame.window_); }
void* HarmonicVisage::nativeHandle() const { return impl_->frame.window_; }

bool HarmonicVisage::snapshot(const std::string& path, int width, int height)
{
    auto& d = *impl_;
    if (d.window || width < 1 || height < 1)
        return false;
    visage::ApplicationEditor editor;
    editor.setWindowless(width,height);
    editor.addChild(&d.frame);
    d.frame.setLogicalSize(static_cast<float>(width),static_cast<float>(height));
    d.frame.setBounds(editor.localBounds());
    editor.drawWindow();
    const auto& screenshot = editor.takeScreenshot();
    const bool success = screenshot.width() > 0 && screenshot.height() > 0;
    if (success) screenshot.save(path);
    editor.removeChild(&d.frame);
    return success;
}
} // namespace harmonicui
