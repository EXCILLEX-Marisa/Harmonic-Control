// Native functional glyph source. Original geometry; no brand artwork.
#pragma once
#include <JuceHeader.h>
namespace limiterui::design {

// Original circular contour mark, inspired by the geometric rhythm of audio tool icons.
inline void drawLimiterMark(juce::Graphics& g,juce::Rectangle<float> bounds,juce::Colour ink,juce::Colour ceiling,juce::Colour)
{
    juce::Graphics::ScopedSaveState state(g);
    g.addTransform(juce::AffineTransform::scale(bounds.getWidth()/48,bounds.getHeight()/48).translated(bounds.getX(),bounds.getY()));
    for(int ring=0;ring<4;++ring){
        const float radius=21-ring*4.4f;
        for(int side=0;side<2;++side){
            const float start=-2.4f+ring*.25f+side*juce::MathConstants<float>::pi;
            juce::Path arc;arc.addCentredArc(24,24,radius,radius,0,start,start+2.65f,true);
            g.setColour(ink.withAlpha(1.f-ring*.12f));
            g.strokePath(arc,juce::PathStrokeType(2.5f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));
        }
    }
    g.setColour(ceiling);g.fillRoundedRectangle(19,21.5f,10,2.5f,1.25f);
}

enum class Glyph { Signal, Time, Transient, Sustain, Peak, Character, LowFrequency, Upward, Quality, Linking, Ceiling, GainMatch, Output, FullDelta, GainDelta, TerminalDelta, GuardDelta, Bypass, Adaptive, Detail, Protection, FilterMinimum, FilterLinear, AntiAlias, FirstOrder, SecondOrder, Gain, TruePeak, Help, Advanced };
inline juce::Path glyphPath(Glyph glyph) { juce::Path p; switch(glyph) {
case Glyph::Advanced:
p.addRectangle(4,4,8,8);p.addRectangle(20,4,8,8);p.addRectangle(4,20,8,8);p.addRectangle(20,20,8,8);
p.startNewSubPath(14,8);p.lineTo(18,8);p.startNewSubPath(14,24);p.lineTo(18,24);break;
case Glyph::Gain:
p.startNewSubPath(4,24);p.lineTo(28,16);p.lineTo(4,8);p.closeSubPath();
p.startNewSubPath(19,7);p.lineTo(27,7);p.startNewSubPath(23,3);p.lineTo(23,11);break;
case Glyph::TruePeak:
p.startNewSubPath(3,24);p.cubicTo(9,24,10,7,16,7);p.cubicTo(22,7,23,24,29,24);
p.startNewSubPath(4,4);p.lineTo(28,4);p.startNewSubPath(10,4);p.lineTo(10,10);p.startNewSubPath(22,4);p.lineTo(22,10);break;
case Glyph::Help:
p.addEllipse(4,4,24,24);p.startNewSubPath(12,12);p.cubicTo(12,6,23,9,19,14);p.lineTo(16,17);p.lineTo(16,19);
p.startNewSubPath(16,23);p.lineTo(16,23.5f);break;
case Glyph::Signal:
p.startNewSubPath(3.0f, 24.0f);
p.lineTo(8.0f, 24.0f);
p.cubicTo(11.0f, 24.0f, 11.0f, 6.0f, 16.0f, 6.0f);
p.cubicTo(20.0f, 6.0f, 19.0f, 25.0f, 24.0f, 25.0f);
p.lineTo(29.0f, 25.0f);
break;
case Glyph::Time:
p.startNewSubPath(16.0f, 4.0f);
p.cubicTo(22.6f, 4.0f, 28.0f, 9.4f, 28.0f, 16.0f);
p.cubicTo(28.0f, 22.6f, 22.6f, 28.0f, 16.0f, 28.0f);
p.cubicTo(9.4f, 28.0f, 4.0f, 22.6f, 4.0f, 16.0f);
p.cubicTo(4.0f, 9.4f, 9.4f, 4.0f, 16.0f, 4.0f);
p.startNewSubPath(16.0f, 9.0f);
p.lineTo(16.0f, 16.0f);
p.lineTo(21.0f, 19.0f);
break;
case Glyph::Transient:
p.startNewSubPath(3.0f, 26.0f);
p.lineTo(10.0f, 26.0f);
p.lineTo(14.0f, 5.0f);
p.lineTo(18.0f, 19.0f);
p.lineTo(21.0f, 19.0f);
p.lineTo(24.0f, 26.0f);
p.lineTo(29.0f, 26.0f);
break;
case Glyph::Sustain:
p.startNewSubPath(3.0f, 25.0f);
p.lineTo(9.0f, 25.0f);
p.lineTo(12.0f, 13.0f);
p.lineTo(24.0f, 13.0f);
p.lineTo(27.0f, 25.0f);
p.lineTo(30.0f, 25.0f);
break;
case Glyph::Peak:
p.startNewSubPath(3.0f, 25.0f);
p.lineTo(8.0f, 25.0f);
p.lineTo(13.0f, 12.0f);
p.lineTo(19.0f, 12.0f);
p.lineTo(24.0f, 25.0f);
p.lineTo(29.0f, 25.0f);
p.startNewSubPath(8.0f, 6.0f);
p.lineTo(24.0f, 6.0f);
p.startNewSubPath(16.0f, 3.0f);
p.lineTo(16.0f, 8.0f);
break;
case Glyph::Character:
p.startNewSubPath(3.0f, 24.0f);
p.lineTo(7.0f, 24.0f);
p.cubicTo(9.0f, 9.0f, 22.0f, 9.0f, 25.0f, 24.0f);
p.lineTo(29.0f, 24.0f);
break;
case Glyph::LowFrequency:
p.startNewSubPath(3.0f, 20.0f);
p.cubicTo(9.0f, 5.0f, 13.0f, 5.0f, 17.0f, 20.0f);
p.cubicTo(21.0f, 35.0f, 25.0f, 21.0f, 29.0f, 14.0f);
break;
case Glyph::Upward:
p.startNewSubPath(3.0f, 25.0f);
p.cubicTo(6.0f, 25.0f, 6.0f, 18.0f, 9.0f, 18.0f);
p.cubicTo(12.0f, 18.0f, 12.0f, 25.0f, 15.0f, 25.0f);
p.lineTo(29.0f, 25.0f);
p.startNewSubPath(22.0f, 19.0f);
p.lineTo(22.0f, 5.0f);
p.startNewSubPath(17.0f, 10.0f);
p.lineTo(22.0f, 5.0f);
p.lineTo(27.0f, 10.0f);
break;
case Glyph::FilterMinimum:
p.startNewSubPath(3,25);p.lineTo(10,25);p.lineTo(10,5);p.cubicTo(13,5,13,24,29,24);
break;
case Glyph::FilterLinear:
p.startNewSubPath(3,25);p.cubicTo(10,25,12,25,16,4);p.cubicTo(20,25,22,25,29,25);
p.startNewSubPath(16,4);p.lineTo(16,28);
break;
case Glyph::AntiAlias:
p.startNewSubPath(3,22);p.lineTo(8,22);p.lineTo(8,10);p.lineTo(15,10);p.lineTo(15,22);p.lineTo(22,22);p.lineTo(22,10);p.lineTo(29,10);
p.startNewSubPath(3,16);p.cubicTo(9,2,13,2,17,16);p.cubicTo(21,30,25,30,29,16);
break;
case Glyph::FirstOrder:
p.startNewSubPath(4,25);p.lineTo(15,7);p.lineTo(28,25);
break;
case Glyph::SecondOrder:
p.startNewSubPath(3,24);p.cubicTo(9,24,9,7,16,7);p.cubicTo(23,7,23,24,29,24);
p.startNewSubPath(3,28);p.cubicTo(9,28,9,11,16,11);p.cubicTo(23,11,23,28,29,28);
break;
case Glyph::Quality:
// Three sampling columns and a reconstructed smooth signal, centred on 16/16.
p.startNewSubPath(5,25);p.lineTo(5,18);p.startNewSubPath(12,25);p.lineTo(12,8);
p.startNewSubPath(20,25);p.lineTo(20,8);p.startNewSubPath(27,25);p.lineTo(27,18);
p.startNewSubPath(3,15);p.cubicTo(9,15,9,4,16,4);p.cubicTo(23,4,23,15,29,15);
break;
case Glyph::Linking:
p.startNewSubPath(12.0f, 9.0f);
p.lineTo(9.0f, 9.0f);
p.cubicTo(2.0f, 9.0f, 2.0f, 23.0f, 9.0f, 23.0f);
p.lineTo(12.0f, 23.0f);
p.startNewSubPath(20.0f, 9.0f);
p.lineTo(23.0f, 9.0f);
p.cubicTo(30.0f, 9.0f, 30.0f, 23.0f, 23.0f, 23.0f);
p.lineTo(20.0f, 23.0f);
p.startNewSubPath(10.0f, 16.0f);
p.lineTo(22.0f, 16.0f);
break;
case Glyph::Ceiling:
p.startNewSubPath(4.0f, 8.0f);
p.lineTo(28.0f, 8.0f);
p.startNewSubPath(10.0f, 22.0f);
p.lineTo(16.0f, 13.0f);
p.lineTo(22.0f, 22.0f);
p.startNewSubPath(16.0f, 13.0f);
p.lineTo(16.0f, 28.0f);
break;
case Glyph::GainMatch:
p.startNewSubPath(4.0f, 11.0f);
p.lineTo(28.0f, 11.0f);
p.startNewSubPath(4.0f, 21.0f);
p.lineTo(28.0f, 21.0f);
p.startNewSubPath(10.0f, 7.0f);
p.lineTo(10.0f, 15.0f);
p.startNewSubPath(22.0f, 17.0f);
p.lineTo(22.0f, 25.0f);
break;
case Glyph::Output:
p.startNewSubPath(3.0f, 13.0f);
p.lineTo(9.0f, 13.0f);
p.lineTo(16.0f, 7.0f);
p.lineTo(16.0f, 25.0f);
p.lineTo(9.0f, 19.0f);
p.lineTo(3.0f, 19.0f);
p.lineTo(3.0f, 13.0f);
p.startNewSubPath(21.0f, 11.0f);
p.cubicTo(26.0f, 13.0f, 26.0f, 19.0f, 21.0f, 21.0f);
p.startNewSubPath(25.0f, 6.0f);
p.cubicTo(33.0f, 11.0f, 33.0f, 21.0f, 25.0f, 26.0f);
break;
case Glyph::FullDelta:
p.startNewSubPath(4.0f, 25.0f);
p.lineTo(16.0f, 5.0f);
p.lineTo(28.0f, 25.0f);
p.lineTo(4.0f, 25.0f);
p.startNewSubPath(11.0f, 20.0f);
p.lineTo(21.0f, 20.0f);
break;
case Glyph::GainDelta:
p.startNewSubPath(5.0f, 25.0f);
p.lineTo(12.0f, 7.0f);
p.lineTo(19.0f, 25.0f);
p.startNewSubPath(8.0f, 18.0f);
p.lineTo(16.0f, 18.0f);
p.startNewSubPath(23.0f, 9.0f);
p.lineTo(29.0f, 9.0f);
p.startNewSubPath(26.0f, 6.0f);
p.lineTo(26.0f, 12.0f);
p.startNewSubPath(23.0f, 21.0f);
p.lineTo(29.0f, 21.0f);
break;
case Glyph::TerminalDelta:
p.startNewSubPath(3.0f, 25.0f);
p.lineTo(8.0f, 25.0f);
p.lineTo(12.0f, 13.0f);
p.lineTo(20.0f, 13.0f);
p.lineTo(24.0f, 25.0f);
p.lineTo(29.0f, 25.0f);
p.startNewSubPath(7.0f, 7.0f);
p.lineTo(25.0f, 7.0f);
p.startNewSubPath(26.0f, 13.0f);
p.lineTo(26.0f, 19.0f);
p.startNewSubPath(23.0f, 16.0f);
p.lineTo(29.0f, 16.0f);
break;
case Glyph::GuardDelta:
p.startNewSubPath(16.0f, 4.0f);
p.lineTo(27.0f, 8.0f);
p.lineTo(27.0f, 17.0f);
p.cubicTo(27.0f, 23.0f, 21.0f, 27.0f, 16.0f, 29.0f);
p.cubicTo(11.0f, 27.0f, 5.0f, 23.0f, 5.0f, 17.0f);
p.lineTo(5.0f, 8.0f);
p.lineTo(16.0f, 4.0f);
p.startNewSubPath(11.0f, 17.0f);
p.lineTo(21.0f, 17.0f);
break;
case Glyph::Bypass:
p.startNewSubPath(7.0f, 7.0f);
p.cubicTo(-1.0f, 14.0f, 3.0f, 28.0f, 16.0f, 28.0f);
p.cubicTo(29.0f, 28.0f, 33.0f, 14.0f, 25.0f, 7.0f);
p.startNewSubPath(16.0f, 3.0f);
p.lineTo(16.0f, 16.0f);
break;
case Glyph::Adaptive:
// Two frequency-dependent recovery envelopes.
p.startNewSubPath(4,6);p.cubicTo(7,6,7,26,15,26);p.lineTo(28,26);
p.startNewSubPath(4,6);p.cubicTo(14,6,15,19,28,19);
p.startNewSubPath(23,4);p.lineTo(23,12);p.startNewSubPath(19,8);p.lineTo(27,8);
break;
case Glyph::Detail:
p.startNewSubPath(3.0f, 21.0f);
p.lineTo(8.0f, 21.0f);
p.lineTo(12.0f, 12.0f);
p.lineTo(16.0f, 21.0f);
p.lineTo(21.0f, 21.0f);
p.startNewSubPath(20.0f, 4.0f);
p.lineTo(20.0f, 12.0f);
p.startNewSubPath(16.0f, 8.0f);
p.lineTo(24.0f, 8.0f);
p.startNewSubPath(26.0f, 16.0f);
p.lineTo(26.0f, 24.0f);
p.startNewSubPath(22.0f, 20.0f);
p.lineTo(30.0f, 20.0f);
break;
case Glyph::Protection:
// Symmetric shield with a centred low-frequency cycle.
p.startNewSubPath(16,3);p.lineTo(27,7);p.lineTo(27,16);
p.cubicTo(27,23,22,27,16,30);p.cubicTo(10,27,5,23,5,16);p.lineTo(5,7);p.closeSubPath();
p.startNewSubPath(8,17);p.cubicTo(11,9,13,9,16,17);p.cubicTo(19,25,21,25,24,17);
break;
} return p; }
inline void drawGlyph(juce::Graphics& g, Glyph id, juce::Rectangle<float> box, juce::Colour colour) {
if(id==Glyph::Gain||id==Glyph::GainMatch||id==Glyph::GainDelta||id==Glyph::Bypass)box=box.withSizeKeepingCentre(box.getWidth()*.74f,box.getHeight());
auto p=glyphPath(id); p.applyTransform(juce::AffineTransform::scale(box.getWidth()/32.f,box.getHeight()/32.f).translated(box.getX(),box.getY()));
g.setColour(colour); g.strokePath(p,juce::PathStrokeType(1.5f,juce::PathStrokeType::curved,juce::PathStrokeType::rounded));
}
}
