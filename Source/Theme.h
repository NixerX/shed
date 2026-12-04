#pragma once
#include <JuceHeader.h>

// Shed's look: flat panels, thin lines, one orange accent. Dark, Light, or follow the system.
namespace shedtheme
{
    inline bool& darkRef() { static bool d = true; return d; }
    inline bool dark() { return darkRef(); }
    inline juce::Colour pick (juce::uint32 d, juce::uint32 l) { return juce::Colour (dark() ? d : l); }

    inline juce::Colour window()    { return pick (0xff1c1c20, 0xffeceef1); }
    inline juce::Colour panel()     { return pick (0xff2a2a2f, 0xffdfe2e7); }
    inline juce::Colour ruler()     { return pick (0xff232327, 0xffd2d6dd); }
    inline juce::Colour lane()      { return pick (0xff26262a, 0xffe6e8ec); }
    inline juce::Colour laneEven()  { return pick (0xff2f2f34, 0xffe1e4e9); }
    inline juce::Colour laneOdd()   { return pick (0xff2c2c31, 0xffe8eaee); }
    inline juce::Colour laneSel()   { return pick (0xff34343b, 0xffd3d9e4); }
    inline juce::Colour header()    { return pick (0xff36363c, 0xffcfd3da); }
    inline juce::Colour headerSel() { return pick (0xff45454d, 0xffc0c6d1); }
    inline juce::Colour roll()      { return pick (0xff1e1e22, 0xfff1f2f5); }
    inline juce::Colour rollWindow(){ return pick (0xff202024, 0xffe9ebef); }
    inline juce::Colour text()      { return pick (0xffe8e8e8, 0xff1b1c20); }
    inline juce::Colour dim()       { return pick (0xff9a9ca6, 0xff5d616c); }
    inline juce::Colour accent()    { return juce::Colour (0xffff7a1a); }

    inline void style (juce::LookAndFeel_V4& l, bool d)
    {
        using CS = juce::LookAndFeel_V4::ColourScheme;
        auto s = d ? juce::LookAndFeel_V4::getDarkColourScheme() : juce::LookAndFeel_V4::getLightColourScheme();
        const auto widget = d ? juce::Colour (0xff3b3b42) : juce::Colour (0xffc9ced6);
        s.setUIColour (CS::windowBackground, d ? juce::Colour (0xff2a2a2f) : juce::Colour (0xffdfe2e7));
        s.setUIColour (CS::widgetBackground, widget);
        s.setUIColour (CS::menuBackground, d ? juce::Colour (0xff2c2c31) : juce::Colour (0xfff4f5f7));
        s.setUIColour (CS::outline, d ? juce::Colour (0xff4a4a52) : juce::Colour (0xffaab0ba));
        s.setUIColour (CS::defaultText, d ? juce::Colour (0xffe8e8e8) : juce::Colour (0xff1b1c20));
        s.setUIColour (CS::defaultFill, accent());
        s.setUIColour (CS::highlightedFill, accent());
        s.setUIColour (CS::highlightedText, juce::Colours::black);
        l.setColourScheme (s);
        l.setColour (juce::TextButton::buttonColourId, widget);
        l.setColour (juce::TextButton::textColourOffId, text());
        l.setColour (juce::TextButton::textColourOnId, text());
        l.setColour (juce::ComboBox::backgroundColourId, widget);
        l.setColour (juce::Slider::thumbColourId, d ? juce::Colour (0xffd0d0d8) : juce::Colour (0xff4a4d55));
        l.setColour (juce::Slider::trackColourId, accent());
        l.setColour (juce::Slider::rotarySliderFillColourId, accent());
        l.setColour (juce::Slider::rotarySliderOutlineColourId, d ? juce::Colour (0xff5a5a64) : juce::Colour (0xff9aa0ab));
        l.setColour (juce::Slider::backgroundColourId, d ? juce::Colour (0xff4a4a52) : juce::Colour (0xffb7bdc7));
        l.setColour (juce::PopupMenu::backgroundColourId, d ? juce::Colour (0xff2c2c31) : juce::Colour (0xfff4f5f7));
        l.setColour (juce::TextEditor::backgroundColourId, d ? juce::Colour (0xff1c1c20) : juce::Colour (0xfffafbfc));
        l.setColour (juce::TextEditor::textColourId, text());
        l.setColour (juce::Label::textColourId, text());
    }

    // mode: 0 = follow the system, 1 = dark, 2 = light
    inline void apply (int mode)
    {
        darkRef() = mode == 1 || mode < 0 || mode > 2 || (mode == 0 && juce::Desktop::getInstance().isDarkModeActive());
        if (auto* l = dynamic_cast<juce::LookAndFeel_V4*> (&juce::LookAndFeel::getDefaultLookAndFeel()))
            style (*l, darkRef());
    }
}
