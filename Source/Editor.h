#pragma once
#include <BinaryData.h>

// Interface built from the PRIVILEGED mockup. Coordinates are mockup pixels minus the white margin.
namespace ui
{
    constexpr int width = 1185, height = 693, left = 37, top = 38;
    inline juce::Rectangle<int> at (int x, int y, int w, int h) { return { x - left, y - top, w, h }; }
    inline juce::Image image (const void* data, int size) { return juce::ImageCache::getFromMemory (data, size); }
}

struct Knob : juce::Slider
{
    float inner0 = 2, inner1 = 27, outer0 = 25, outer1 = 31, limit = 138;
    bool reversed = false;

    double valueToProportionOfLength (double v) override
    {
        const double p = juce::Slider::valueToProportionOfLength (v);
        return reversed ? 1.0 - p : p;
    }
    double proportionOfLengthToValue (double p) override
    {
        return juce::Slider::proportionOfLengthToValue (reversed ? 1.0 - p : p);
    }
    bool hitTest (int x, int y) override
    {
        return juce::Point<int> (x, y).getDistanceFrom (getLocalBounds().getCentre()) <= getWidth() / 2;
    }
    void paint (juce::Graphics& g) override
    {
        const auto c = getLocalBounds().toFloat().getCentre();
        const float a = juce::degreesToRadians (-limit + 2 * limit * (float) valueToProportionOfLength (getValue()));
        auto mark = [&] (float r0, float r1, juce::Colour colour, float thickness)
        {
            g.setColour (colour);
            g.drawLine ({ c.getPointOnCircumference (r0, a), c.getPointOnCircumference (r1, a) }, thickness);
        };
        if (inner1 > 0) mark (inner0, inner1, juce::Colour (0xff111111), 4.0f);
        mark (outer0, outer1, juce::Colour (0xffeeeeee), outer1 > 60 ? 3.5f : 4.0f);
    }
};

struct Fader : juce::Slider
{
    juce::Image cap = ui::image (BinaryData::cap_png, BinaryData::cap_pngSize);
    void paint (juce::Graphics& g) override
    {
        const float x = (float) getPositionOfValue (getValue());
        g.drawImageAt (cap, juce::roundToInt (x) - cap.getWidth() / 2, (getHeight() - cap.getHeight()) / 2);
    }
};

struct SpriteButton : juce::Button
{
    juce::Image on, off;
    float font = 14.5f;
    SpriteButton() : juce::Button ({}) {}
    void paintButton (juce::Graphics& g, bool, bool) override
    {
        const bool lit = getToggleState();
        g.drawImage (lit ? on : off, getLocalBounds().toFloat());
        g.setColour (juce::Colour (lit ? 0xff2a1a08 : 0xfff0f0f0));
        g.setFont (juce::FontOptions (font, juce::Font::bold));
        g.drawText (getButtonText(), getLocalBounds(), juce::Justification::centred);
    }
};

class Panel : public juce::Component, private juce::Timer
{
public:
    explicit Panel (Privileged& pr) : p (pr)
    {
        struct Spec { const char* id; int x, y; float limit; };
        const Spec specs[] = { { "input", 256, 211, 150 }, { "output", 1002, 211, 150 }, { "attack", 183, 430, 138 },
                               { "release", 330, 429, 138 }, { "schpf", 629, 445, 150 }, { "iron", 927, 429, 138 },
                               { "mix", 1076, 429, 138 }, { "reso", 183, 586, 145 }, { "deess", 330, 586, 145 },
                               { "low", 487, 586, 143 }, { "mid", 629, 586, 143 }, { "high", 772, 586, 143 } };
        for (int i = 0; i < 12; ++i)
        {
            auto& k = knobs[i];
            const auto& s = specs[i];
            const juce::String id (s.id);
            int size = 66;
            if (i < 2) { k.inner1 = 0; k.outer0 = 48; k.outer1 = 76; size = 156; }
            k.limit = s.limit;
            k.reversed = id == "release";   // panel reads fast -> slow
            setUp (k, juce::Slider::RotaryHorizontalVerticalDrag, id, links[i]);
            k.setBounds (ui::at (s.x - size / 2, s.y - size / 2, size, size));
        }
        for (int i : { 0, 1, 9, 10, 11 })
            knobs[i].textFromValueFunction = [] (double v) { return juce::String (v, 1) + " dB"; };
        knobs[4].textFromValueFunction = [] (double v) { return v <= 20.5 ? juce::String ("Off") : juce::String (juce::roundToInt (v)) + " Hz"; };
        knobs[2].textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (800.0 * std::pow (20.0 / 800.0, (v - 1.0) / 6.0))) + " us"; };
        knobs[3].textFromValueFunction = [] (double v) { return juce::String (juce::roundToInt (1100.0 * std::pow (50.0 / 1100.0, (v - 1.0) / 6.0))) + " ms"; };

        setUp (amount, juce::Slider::LinearHorizontal, "tone", links[12]);
        amount.setBounds (ui::at (891, 675, 223, 29));

        const char* ratioNames[] = { "4", "8", "12", "20", "ALL" };
        const char* styleNames[] = { "AIR", "WARM", "FORWARD", "PUNCH", "SMOOTH" };
        for (int i = 0; i < 5; ++i)
        {
            setUp (ratios[i], ratioNames[i], ui::image (BinaryData::lit_png, BinaryData::lit_pngSize),
                   ui::image (BinaryData::dark_png, BinaryData::dark_pngSize), 14.5f);
            const int ratioX[] = { 484, 542, 601, 660, 718 };
            ratios[i].setBounds (ui::at (ratioX[i], 334, 58, 30));
            ratios[i].onClick = [this, i] { ratioLink->setValueAsCompleteGesture ((float) i); };
            setUp (styles[i], styleNames[i], ui::image (BinaryData::tlit_png, BinaryData::tlit_pngSize),
                   ui::image (BinaryData::tdark_png, BinaryData::tdark_pngSize), 14.5f);
            const int styleX[] = { 447, 520, 594, 668, 741 };
            styles[i].setBounds (ui::at (styleX[i], 673, 71, 30));
            styles[i].onClick = [this, i] { styleLink->setValueAsCompleteGesture ((float) i); };
        }
        setUp (limiter, "LIMITER", ui::image (BinaryData::limlit_png, BinaryData::limlit_pngSize),
               ui::image (BinaryData::tdark_png, BinaryData::tdark_pngSize), 14.5f);
        limiter.setClickingTogglesState (true);
        limiter.setBounds (ui::at (966, 572, 72, 29));
        limiterLink = std::make_unique<APVTS::ButtonAttachment> (p.state, "limiter", limiter);

        ratioLink = choice ("ratio", ratios);
        styleLink = choice ("style", styles);
        setSize (ui::width, ui::height);
        startTimerHz (30);
    }

    void paint (juce::Graphics& g) override
    {
        g.drawImageAt (background, 0, 0);

        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (ui::at (498, 138, 262, 114));    // meter glass
        const juce::Point<float> pivot (634.0f - ui::left, 290.0f - ui::top);
        const float a = juce::degreesToRadians (angle (needle));
        g.setColour (juce::Colour (0xffb5342a));
        g.drawLine ({ pivot, pivot.getPointOnCircumference (128.0f, a) }, 2.5f);
    }

private:
    static float angle (float db)   // follows the printed scale
    {
        const float dbs[] = { 0, 3, 6, 10, 15, 20 };
        const float deg[] = { 14.6f, -4.0f, -16.1f, -27.1f, -37.4f, -47.9f };
        db = juce::jlimit (0.0f, 20.0f, db);
        int i = 0;
        while (i < 4 && db > dbs[i + 1]) ++i;
        return juce::jmap (db, dbs[i], dbs[i + 1], deg[i], deg[i + 1]);
    }

    void setUp (juce::Slider& s, juce::Slider::SliderStyle style, const juce::String& id,
                std::unique_ptr<APVTS::SliderAttachment>& link)
    {
        s.setSliderStyle (style);
        s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
        s.setPopupDisplayEnabled (true, false, this);
        addAndMakeVisible (s);
        link = std::make_unique<APVTS::SliderAttachment> (p.state, id, s);
        auto* param = p.state.getParameter (id);
        s.setDoubleClickReturnValue (true, param->convertFrom0to1 (param->getDefaultValue()));
    }

    void setUp (SpriteButton& b, const char* text, juce::Image on, juce::Image off, float font)
    {
        b.setButtonText (text);
        b.on = on;  b.off = off;  b.font = font;
        addAndMakeVisible (b);
    }

    std::unique_ptr<juce::ParameterAttachment> choice (const char* id, SpriteButton (&buttons)[5])
    {
        auto link = std::make_unique<juce::ParameterAttachment> (*p.state.getParameter (id), [&buttons] (float v)
        {
            for (int i = 0; i < 5; ++i)
                buttons[i].setToggleState (i == (int) v, juce::dontSendNotification);
        });
        link->sendInitialUpdate();
        return link;
    }

    void timerCallback() override
    {
        needle += 0.35f * (p.meterGR.exchange (0.0f) - needle);
        repaint (ui::at (498, 138, 262, 114));
    }

    Privileged& p;
    juce::Image background = ui::image (BinaryData::bg_png, BinaryData::bg_pngSize);
    Knob knobs[12];
    Fader amount;
    SpriteButton ratios[5], styles[5], limiter;
    std::unique_ptr<APVTS::SliderAttachment> links[13];
    std::unique_ptr<APVTS::ButtonAttachment> limiterLink;
    std::unique_ptr<juce::ParameterAttachment> ratioLink, styleLink;
    float needle = 0.0f;
};

class Editor : public juce::AudioProcessorEditor
{
public:
    explicit Editor (Privileged& p) : AudioProcessorEditor (p), panel (p)
    {
        addAndMakeVisible (panel);
        setResizable (true, true);
        getConstrainer()->setFixedAspectRatio ((double) ui::width / ui::height);
        setResizeLimits (770, 450, 1540, 901);
        setSize (1000, 585);
    }

    void resized() override
    {
        panel.setTransform (juce::AffineTransform::scale ((float) getWidth() / ui::width));
    }

private:
    Panel panel;
};
