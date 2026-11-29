#include "LimiterLookAndFeel.h"
#include "Typography.h"
#include "design/FunctionalGlyphs.h"
namespace limiterui {
LimiterLookAndFeel::LimiterLookAndFeel(){setSkin(theme::Skin::Graphite);}
void LimiterLookAndFeel::setSkin(theme::Skin skin)
{
    skin_=skin;const auto& p=palette();
    setColour(juce::ComboBox::backgroundColourId,p.panel);setColour(juce::ComboBox::outlineColourId,p.border);
    setColour(juce::ComboBox::arrowColourId,p.muted);setColour(juce::ComboBox::textColourId,p.text);
    setColour(juce::PopupMenu::backgroundColourId,p.panel);setColour(juce::PopupMenu::highlightedBackgroundColourId,p.accentDim);
    setColour(juce::PopupMenu::textColourId,p.text);setColour(juce::PopupMenu::highlightedTextColourId,p.text);
    setColour(juce::TooltipWindow::backgroundColourId,p.panel);setColour(juce::TooltipWindow::outlineColourId,p.border);setColour(juce::TooltipWindow::textColourId,p.text);
    setColour(juce::ScrollBar::backgroundColourId,p.panel);setColour(juce::ScrollBar::thumbColourId,p.borderLight);setColour(juce::ScrollBar::trackColourId,p.panel);
    setColour(juce::TextButton::textColourOnId,p.accent);setColour(juce::TextButton::textColourOffId,p.text);
    setColour(juce::Label::textColourId,p.text);
}
void LimiterLookAndFeel::drawRotarySlider(juce::Graphics& g,int x,int y,int w,int h,float pos,float start,float end,juce::Slider& s)
{
    const auto& p=palette();auto r=juce::Rectangle<float>(float(x),float(y),float(w),float(h)).reduced(6);
    const float radius=std::max(2.f,std::min(r.getWidth(),r.getHeight())*.5f-2);
    const auto c=r.getCentre();const float angle=juce::jlimit(start,end,start+pos*(end-start));
    juce::Path track;track.addCentredArc(c.x,c.y,radius,radius,0,start,end,true);
    const juce::PathStrokeType stroke(2.8f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded);
    g.setColour(p.knobTrack);g.strokePath(track,stroke);
    const bool enabled=s.isEnabled();const bool bipolar=bool(s.getProperties().getWithDefault("bipolar",false));
    const float from=bipolar?(start+end)*.5f:start;
    if(enabled && std::abs(angle-from)>.003f){juce::Path arc;arc.addCentredArc(c.x,c.y,radius,radius,0,std::min(from,angle),std::max(from,angle),true);g.setColour(bool(s.getProperties().getWithDefault("peakColour",false))?p.reduction:int(s.getProperties().getWithDefault("colourRole",0))==1?p.lf:int(s.getProperties().getWithDefault("colourRole",0))==2?p.upward:p.accentGlow);g.strokePath(arc,stroke);}
    // Round193：Release 的第二层填充——FA 自适应释放长度占比。
    const auto adaptiveFill = static_cast<float>(
        s.getProperties().getWithDefault("adaptiveFill", 0.0f));
    if (enabled && adaptiveFill > 1.0e-4f && std::abs(angle-from) > .003f)
    {
        const auto adaptiveEnd = from + (angle - from) * adaptiveFill;
        juce::Path adaptive;
        adaptive.addCentredArc(c.x, c.y, radius - 5.0f, radius - 5.0f, 0,
                               std::min(from, adaptiveEnd),
                               std::max(from, adaptiveEnd), true);
        g.setColour(p.warn.withMultipliedAlpha(.9f));
        g.strokePath(adaptive, juce::PathStrokeType(
            2.2f, juce::PathStrokeType::curved,
            juce::PathStrokeType::rounded));
    }
    // A thin outer beam follows exactly the same value and origin as the main arc.
    juce::Path outerTrack;outerTrack.addCentredArc(c.x,c.y,radius+3,radius+3,0,start,end,true);
    g.setColour(p.knobTrack.withAlpha(.65f));g.strokePath(outerTrack,juce::PathStrokeType(.8f));
    if(enabled && std::abs(angle-from)>.003f){
        juce::Path beam;beam.addCentredArc(c.x,c.y,radius+3,radius+3,0,std::min(from,angle),std::max(from,angle),true);
        const auto ink=bool(s.getProperties().getWithDefault("peakColour",false))?p.reduction:int(s.getProperties().getWithDefault("colourRole",0))==1?p.lf:int(s.getProperties().getWithDefault("colourRole",0))==2?p.upward:p.accent;
        g.setColour(ink.withAlpha(.12f));g.strokePath(beam,juce::PathStrokeType(3.5f));
        g.setColour(ink);g.strokePath(beam,juce::PathStrokeType(.9f));
    }
    // Analytic layered shadow: no per-frame blur, allocations or image filters.
    const auto faceRadius=std::max(1.f,radius-6.f);
    const auto face=juce::Rectangle<float>(faceRadius*2,faceRadius*2).withCentre(c);
    for(int i=5;i>=1;--i){
        g.setColour(p.knobPointer.withAlpha(enabled?.014f:.006f));
        g.fillEllipse(face.expanded(float(i)*.55f).translated(.7f,2.f+float(i)*.25f));
    }
    g.setGradientFill(juce::ColourGradient(enabled?p.knobFaceHighlight:p.knobFace,face.getX(),face.getY(),
        enabled?p.knobFace:p.knobFace.interpolatedWith(p.panel,.4f),face.getRight(),face.getBottom(),false));g.fillEllipse(face);
    g.setColour(p.border);g.drawEllipse(face,.9f);
    juce::Path rim;rim.addCentredArc(c.x,c.y,faceRadius-1,faceRadius-1,0,-2.3f,.7f,true);
    g.setColour(p.knobFaceHighlight.withAlpha(.95f));g.strokePath(rim,juce::PathStrokeType(1.f));
    // JUCE rotary angles start at twelve o'clock, matching drag position.
    const auto v=juce::Point<float>(std::sin(angle),-std::cos(angle));
    g.setColour(enabled?p.knobPointer:p.disabled);
    g.drawLine({c+v*(faceRadius*.57f),c+v*(faceRadius*.88f)},design::metrics::pointer);
    if(s.getProperties().contains("centreGlyph"))
        design::drawGlyph(g,static_cast<design::Glyph>(int(s.getProperties()["centreGlyph"])),
            {c.x-12,c.y-12,24,24},enabled?p.knobPointer:p.disabled);
    for(const auto a:{start,end}){
        const auto tick=c+juce::Point<float>(std::sin(a),-std::cos(a))*(radius+5.f);
        g.fillEllipse(tick.x-1.25f,tick.y-1.25f,2.5f,2.5f);
    }
    if(enabled){const auto hover=static_cast<float>(s.getProperties().getWithDefault("hoverAmount",s.isMouseOverOrDragging()?1.f:0.f));
        if(hover>0){g.setColour(p.borderLight.withAlpha(hover));g.drawEllipse(r.reduced(.5f),1);}}
}
void LimiterLookAndFeel::drawLinearSlider(juce::Graphics& g,int x,int y,int w,int h,
    float pos,float minPos,float maxPos,juce::Slider::SliderStyle style,juce::Slider& s)
{
    if (style != juce::Slider::LinearVertical && style != juce::Slider::LinearHorizontal)
    {
        juce::LookAndFeel_V4::drawLinearSlider(g,x,y,w,h,pos,minPos,maxPos,style,s);
        return;
    }
    const auto& p=palette();
    const bool vertical=style==juce::Slider::LinearVertical;
    const bool enabled=s.isEnabled();
    const auto centre=vertical?float(x)+w*.5f:float(y)+h*.5f;
    const auto low=vertical?float(y):float(x);
    const auto high=vertical?float(y+h):float(x+w);
    pos=juce::jlimit(low,high,pos);
    auto origin=vertical?high:low;
    if(s.getMinimum()<0 && s.getMaximum()>0)
        origin=juce::jlimit(low,high,s.getPositionOfValue(0));
    const auto a=vertical?juce::Point<float>{centre,low}:juce::Point<float>{low,centre};
    const auto b=vertical?juce::Point<float>{centre,high}:juce::Point<float>{high,centre};
    const auto from=vertical?juce::Point<float>{centre,origin}:juce::Point<float>{origin,centre};
    const auto to=vertical?juce::Point<float>{centre,pos}:juce::Point<float>{pos,centre};
    if(vertical&&bool(s.getProperties().getWithDefault("graphInput",false))){
        const bool ceiling=bool(s.getProperties().getWithDefault("ceilingRail",false));
        if(ceiling){
            // The bars and dB ticks below belong to MeterRail; this is their movable cap.
            const float left=21.f,right=67.f;
            g.setColour(p.knobPointer.withAlpha(.14f));g.drawLine(left,pos+1,right,pos+1,3.f);
            g.setColour(enabled?p.text:p.disabled);g.drawLine(left,pos,right,pos,1.5f);
            g.setColour(enabled?p.accent:p.disabled);g.fillEllipse(right-4,pos-4,8,8);
            g.setColour(p.knobFaceHighlight);g.fillEllipse(right-1.5f,pos-1.5f,3,3);
                return;
        }
        // Small crossbar cap on a dedicated input strip; no floating card or paddle.
        g.setColour(p.knobTrack);g.drawLine({a,b},2.f);
        g.setColour(p.accent);g.drawLine({from,to},2.5f);
        g.setColour(p.borderLight);g.drawHorizontalLine(juce::roundToInt(origin),centre-7,centre+7);
        const auto handle=juce::Rectangle<float>(24,9).withCentre(to);
        g.setColour(p.knobPointer.withAlpha(.16f));g.fillRoundedRectangle(handle.translated(0,1.5f),2);
        g.setColour(enabled?p.text:p.disabled);g.fillRoundedRectangle(handle,2);
        g.setColour(enabled?p.accent:p.disabled);g.drawHorizontalLine(juce::roundToInt(pos),centre-8,centre+8);
        return;
    }

    g.setColour(p.knobTrack);g.drawLine({a,b},design::metrics::faderRail);
    g.setColour(enabled?p.accentGlow:p.disabled);g.drawLine({from,to},vertical?design::metrics::faderRail:4.f);
    // Width of the component remains the hit target; only its painted rail is slim.
    auto thumb=vertical?juce::Rectangle<float>(16,24).withCentre(to)
                       :juce::Rectangle<float>(20,20).withCentre(to);
    g.setColour(enabled?p.knobFaceHighlight:p.knobFace);g.fillRoundedRectangle(thumb,vertical?3.f:8.f);
    g.setColour(s.hasKeyboardFocus(false)?p.accent:s.isMouseOverOrDragging()?p.borderLight:p.border);
    g.drawRoundedRectangle(thumb.reduced(.5f),vertical?3.f:8.f,s.hasKeyboardFocus(false)?2.f:1.f);
    if(vertical)
    {
        g.setColour(enabled?p.knobPointer:p.disabled);
        g.drawHorizontalLine(juce::roundToInt(pos),centre-4,centre+4);
    }
}
void LimiterLookAndFeel::drawToggleButton(juce::Graphics& g,juce::ToggleButton& b,bool hover,bool down)
{
    const auto& p=palette();const bool on=b.getToggleState();const auto y=b.getHeight()*.5f;
    const auto trackWidth=std::min(design::metrics::toggleWidth,float(b.getWidth()));
    const auto trackHeight=std::min(design::metrics::toggleHeight,float(b.getHeight()));
    const auto thumb=std::max(0.f,trackHeight-4.f);
    const bool labelFirst=bool(b.getProperties().getWithDefault("labelFirst",false));
    const float offset=labelFirst?float(b.getWidth())-trackWidth:0;
    const float position=static_cast<float>(b.getProperties().getWithDefault("togglePosition",on?1.f:0.f));
    juce::Graphics::ScopedSaveState save(g);g.addTransform(juce::AffineTransform::translation(offset,0));
    g.setColour(b.isEnabled()?p.knobTrack.interpolatedWith(p.accentGlow,position):p.panelRaised);
    g.fillRoundedRectangle(0,y-trackHeight*.5f,trackWidth,trackHeight,trackHeight*.5f);
    g.setColour(b.isEnabled()?p.border.interpolatedWith(p.accent,position):p.border);
    g.drawRoundedRectangle(.5f,y-trackHeight*.5f+.5f,trackWidth-1,trackHeight-1,trackHeight*.5f,1);
    g.setColour(b.isEnabled()?p.knobFaceHighlight:p.knobFace);
    g.fillEllipse(2.f+position*std::max(0.f,trackWidth-thumb-4.f),y-thumb*.5f,thumb,thumb);
    g.addTransform(juce::AffineTransform::translation(-offset,0));
    g.setColour(b.isEnabled()?(on||hover||down?p.text:p.text):p.disabled);g.setFont(type::text(14,false));
    g.drawText(b.getButtonText(),labelFirst?0:40,0,std::max(0,b.getWidth()-42),b.getHeight(),juce::Justification::centredLeft);
}
void LimiterLookAndFeel::drawComboBox(juce::Graphics& g,int w,int h,bool down,int,int,int,int,juce::ComboBox& b)
{
    const auto& p=palette();auto r=juce::Rectangle<float>(0,0,float(w),float(h));
    g.setColour(down?p.accentDim:p.panel);g.fillRoundedRectangle(r,4);
    g.setColour(b.hasKeyboardFocus(true)?p.accent:b.isMouseOver()?p.borderLight:p.border);g.drawRoundedRectangle(r.reduced(.5f),4,b.hasKeyboardFocus(true)?2.f:1.f);
    juce::Path v;v.startNewSubPath(float(w-20),h*.5f-2);v.lineTo(float(w-16),h*.5f+2);v.lineTo(float(w-12),h*.5f-2);
    g.setColour(b.isEnabled()?p.muted:p.disabled);g.strokePath(v,juce::PathStrokeType(1.4f));
}
juce::Font LimiterLookAndFeel::getComboBoxFont(juce::ComboBox&){return type::text(14);}
juce::Font LimiterLookAndFeel::getTextButtonFont(juce::TextButton&,int){return type::text(13,true);}
juce::Font LimiterLookAndFeel::getPopupMenuFont(){return type::text(14);}
void LimiterLookAndFeel::positionComboBoxText(juce::ComboBox& b,juce::Label& l)
{l.setBounds(12,1,std::max(0,b.getWidth()-38),std::max(0,b.getHeight()-2));l.setFont(getComboBoxFont(b));l.setMinimumHorizontalScale(1);l.setJustificationType(juce::Justification::centredLeft);}
void LimiterLookAndFeel::drawButtonBackground(juce::Graphics& g,juce::Button& b,const juce::Colour&,bool hover,bool down)
{
    const auto& p=palette();auto r=b.getLocalBounds().toFloat();
    if(bool(b.getProperties().getWithDefault("flat",false))){
        const auto amount=static_cast<float>(b.getProperties().getWithDefault("hoverAmount",hover?1.f:0.f));
        if(b.getToggleState()||amount>0||down){g.setColour(b.getToggleState()?p.accentDim:p.panelRaised.withAlpha(down?1.f:amount));g.fillRoundedRectangle(r,4);}
        if(bool(b.getProperties().getWithDefault("settingsGlyph",false))){
            const auto c=r.getCentre();juce::Path gear;gear.addStar(c,8,8,12);
            g.setColour(p.text);g.fillPath(gear);g.setColour(p.panel);g.fillEllipse(c.x-4,c.y-4,8,8);
        }return;
    }
    if(bool(b.getProperties().getWithDefault("navigation",false))) {
        g.setColour(p.panel);g.fillRect(r);if(b.getToggleState()){g.setColour(p.accent);g.fillRect(8.f,r.getHeight()-2,r.getWidth()-16,2.f);}
        return;
    }
    g.setColour(b.getToggleState()||down?p.accentDim:hover?p.panelRaised:p.panel);g.fillRoundedRectangle(r,4);
    g.setColour(b.getToggleState()||b.hasKeyboardFocus(true)?p.accent:hover?p.borderLight:p.border);
    g.drawRoundedRectangle(r.reduced(.5f),4,b.hasKeyboardFocus(true)?2.f:1.f);
}
void LimiterLookAndFeel::drawButtonText(juce::Graphics& g,juce::TextButton& b,bool hover,bool down)
{
    if(bool(b.getProperties().getWithDefault("settingsGlyph",false)))return;
    if(bool(b.getProperties().getWithDefault("flat",false))||bool(b.getProperties().getWithDefault("advancedGlyph",false))){
        const auto& p=palette();g.setColour(b.getToggleState()?p.accent:p.text);g.setFont(type::text(14,b.getToggleState()));
        auto area=b.getLocalBounds();
        if(bool(b.getProperties().getWithDefault("advancedGlyph",false))){
            area.removeFromRight(18);const auto x=float(b.getWidth()-13),y=b.getHeight()*.5f;
            const auto direction=b.getToggleState()?-1.f:1.f;
            juce::Path chevron;chevron.startNewSubPath(x-4,y-2*direction);chevron.lineTo(x,y+2*direction);chevron.lineTo(x+4,y-2*direction);
            g.strokePath(chevron,juce::PathStrokeType(1.5f));
        }
        g.drawText(b.getButtonText().toUpperCase(),area,juce::Justification::centred);
        return;
    }
    juce::LookAndFeel_V4::drawButtonText(g,b,hover,down);
}
}

namespace limiterui {
namespace {
juce::TextLayout helpLayout(const juce::String& text,float width,juce::Colour ink){
    juce::AttributedString content;content.append(text,type::text(14),ink);
    juce::TextLayout layout;layout.createLayout(content,width);return layout;
}
}
juce::Rectangle<int> LimiterLookAndFeel::getTooltipBounds(const juce::String& text,juce::Point<int> at,juce::Rectangle<int> area){
    const int width=std::min(464,std::max(80,area.getWidth()-16));
    const auto layout=helpLayout(text,float(width-24),palette().text);
    return juce::Rectangle<int>(at.x+16,at.y+24,width,juce::roundToInt(std::ceil(layout.getHeight()))+24).constrainedWithin(area.reduced(4));
}
void LimiterLookAndFeel::drawTooltip(juce::Graphics& g,const juce::String& text,int w,int h){
    const auto& p=palette();g.fillAll(p.panel);
    g.setColour(p.border);g.drawRect(0,0,w,h,1);
    helpLayout(text,float(w-24),p.text).draw(g,{12,12,float(w-24),float(h-24)});
}
}
