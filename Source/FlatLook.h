#pragma once
// Flat, Ableton-ish controls shared by Shed and Shed Live: square-ish flat buttons, thin outlines,
// thin slider tracks with a small block thumb, arc knobs. Colours come from the current colour scheme.
#include <juce_gui_basics/juce_gui_basics.h>

class FlatLook : public juce::LookAndFeel_V4
{
public:
    juce::Colour accent { 0xffff7a1a };

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour& backgroundColour,
                               bool highlighted, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (0.5f);
        auto c = backgroundColour;
        if (down) c = c.contrasting (0.18f);
        else if (highlighted) c = c.contrasting (0.08f);
        g.setColour (c);
        g.fillRoundedRectangle (r, 2.0f);
        g.setColour (findColour (juce::ComboBox::outlineColourId).withAlpha (0.6f));
        g.drawRoundedRectangle (r, 2.0f, 1.0f);
    }

    juce::Font getTextButtonFont (juce::TextButton&, int h) override { return juce::FontOptions (juce::jmin (14.0f, h * 0.55f)); }

    void drawComboBox (juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) override
    {
        auto r = juce::Rectangle<float> (0, 0, (float) w, (float) h).reduced (0.5f);
        g.setColour (box.findColour (juce::ComboBox::backgroundColourId));
        g.fillRoundedRectangle (r, 2.0f);
        g.setColour (box.findColour (juce::ComboBox::outlineColourId).withAlpha (box.hasKeyboardFocus (true) ? 1.0f : 0.6f));
        g.drawRoundedRectangle (r, 2.0f, 1.0f);
        juce::Path p;
        const float ax = (float) w - 12.0f, ay = (float) h * 0.5f;
        p.addTriangle (ax - 4, ay - 2, ax + 4, ay - 2, ax, ay + 3);
        g.setColour (box.findColour (juce::ComboBox::arrowColourId).withAlpha (box.isEnabled() ? 0.9f : 0.3f));
        g.fillPath (p);
    }

    void drawLinearSlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                           juce::Slider::SliderStyle style, juce::Slider& s) override
    {
        if (style != juce::Slider::LinearHorizontal && style != juce::Slider::LinearVertical)
        {
            LookAndFeel_V4::drawLinearSlider (g, x, y, w, h, pos, minPos, maxPos, style, s);
            return;
        }
        const bool horiz = style == juce::Slider::LinearHorizontal;
        auto track = horiz ? juce::Rectangle<float> ((float) x, y + h * 0.5f - 1.5f, (float) w, 3.0f)
                           : juce::Rectangle<float> (x + w * 0.5f - 1.5f, (float) y, 3.0f, (float) h);
        g.setColour (s.findColour (juce::Slider::backgroundColourId));
        g.fillRect (track);
        // fill from the slider's zero (or its minimum) to the value
        const double zero = juce::jlimit (s.getMinimum(), s.getMaximum(), 0.0);
        const float zp = (float) s.getPositionOfValue (zero) + (horiz ? (float) x : (float) y);
        g.setColour (s.findColour (juce::Slider::trackColourId));
        if (horiz) g.fillRect (juce::Rectangle<float> (juce::jmin (zp, pos), track.getY(), std::abs (pos - zp), 3.0f));
        else       g.fillRect (juce::Rectangle<float> (track.getX(), juce::jmin (zp, pos), 3.0f, std::abs (pos - zp)));
        auto thumb = horiz ? juce::Rectangle<float> (6.0f, juce::jmin ((float) h, 16.0f)).withCentre ({ pos, y + h * 0.5f })
                           : juce::Rectangle<float> (juce::jmin ((float) w, 16.0f), 6.0f).withCentre ({ x + w * 0.5f, pos });
        g.setColour (s.findColour (juce::Slider::thumbColourId));
        g.fillRoundedRectangle (thumb, 1.5f);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos, float a0, float a1, juce::Slider& s) override
    {
        auto r = juce::Rectangle<float> ((float) x, (float) y, (float) w, (float) h).reduced (3.0f);
        const float radius = juce::jmin (r.getWidth(), r.getHeight()) * 0.5f;
        const auto c = r.getCentre();
        const float ang = a0 + pos * (a1 - a0);
        juce::Path bg, val;
        bg.addCentredArc (c.x, c.y, radius, radius, 0, a0, a1, true);
        g.setColour (s.findColour (juce::Slider::rotarySliderOutlineColourId));
        g.strokePath (bg, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
        const float zeroAng = s.getMinimum() < 0.0 && s.getMaximum() > 0.0 ? (a0 + a1) * 0.5f : a0;
        val.addCentredArc (c.x, c.y, radius, radius, 0, juce::jmin (zeroAng, ang), juce::jmax (zeroAng, ang), true);
        g.setColour (s.findColour (juce::Slider::rotarySliderFillColourId));
        g.strokePath (val, juce::PathStrokeType (2.5f, juce::PathStrokeType::curved, juce::PathStrokeType::butt));
        g.setColour (s.findColour (juce::Slider::thumbColourId));
        g.drawLine (c.x, c.y, c.x + (radius - 1) * std::sin (ang), c.y - (radius - 1) * std::cos (ang), 1.8f);
    }

    void drawTickBox (juce::Graphics& g, juce::Component& c, float x, float y, float w, float h, bool ticked, bool, bool, bool) override
    {
        auto r = juce::Rectangle<float> (x, y, w, h).reduced (1.0f);
        g.setColour (c.findColour (juce::ToggleButton::tickDisabledColourId).withAlpha (0.8f));
        g.drawRoundedRectangle (r, 2.0f, 1.0f);
        if (ticked)
        {
            g.setColour (accent);
            g.fillRoundedRectangle (r.reduced (3.0f), 1.5f);
        }
    }
};
