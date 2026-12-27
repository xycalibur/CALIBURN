#pragma once

struct ChromeLook : juce::LookAndFeel_V4
{
    ChromeLook()
    {
        setColour (juce::Slider::thumbColourId, juce::Colours::white);
        setColour (juce::Slider::trackColourId, juce::Colour (0xffbbbbbb));
        setColour (juce::Slider::backgroundColourId, juce::Colour (0xff555555));
        setColour (juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
        setColour (juce::ComboBox::backgroundColourId, juce::Colour (0xff111111));
        setColour (juce::TextButton::buttonColourId, juce::Colour (0xff777777));
        setColour (juce::TextButton::buttonOnColourId, juce::Colours::white);
        setColour (juce::TextButton::textColourOnId, juce::Colours::black);
    }
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider&) override
    {
        const float r = (float) juce::jmin (w, h) * 0.5f - 6, cx = x + w * 0.5f, cy = y + h * 0.5f;
        const float angle = start + pos * (end - start);
        g.setGradientFill (juce::ColourGradient (juce::Colours::white, cx - r, cy - r,
                                                 juce::Colour (0xff222222), cx + r, cy + r, false));
        g.fillEllipse (cx - r + 5, cy - r + 5, 2 * r - 10, 2 * r - 10);
        juce::Path arc; arc.addCentredArc (cx, cy, r, r, 0, start, angle, true);
        g.setColour (juce::Colours::white); g.strokePath (arc, juce::PathStrokeType (3));
        juce::Path needle; needle.addRectangle (-1.5f, -r + 7, 3.0f, r * 0.55f);
        g.setColour (juce::Colours::black);
        g.fillPath (needle, juce::AffineTransform::rotation (angle).translated (cx, cy));
    }
};

class CaliburnEditor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit CaliburnEditor (Caliburn& p) : AudioProcessorEditor (p), proc (p)
    {
        setLookAndFeel (&look);
        const auto& params = p.getParameters();
        const char* names[] = { "FORGE", "PITCH", "HARM", "ODD/EVEN", "NOISE", "NOISE DECAY",
                                "BURN", "CHAR", "DRIVE", "MIX", "MASTER GAIN" };
        for (int i = 0; i < 11; ++i)
        {
            auto& s = sliders[(size_t) i];
            const bool bar = i == 0 || i == 10;
            s.setSliderStyle (bar ? juce::Slider::LinearHorizontal : juce::Slider::RotaryVerticalDrag);
            s.setTextBoxStyle (bar ? juce::Slider::TextBoxRight : juce::Slider::TextBoxBelow, false, 64, 18);
            addAndMakeVisible (s);
            auto& param = *static_cast<juce::RangedAudioParameter*> (params[i]);
            links.add (new juce::SliderParameterAttachment (param, s));
            s.textFromValueFunction = [i] (double v) { return juce::String (v, i == 2 ? 2 : 0); };
            s.updateText();
            auto& l = labels[(size_t) i];
            l.setText (names[i], juce::dontSendNotification);
            l.setJustificationType (juce::Justification::centred);
            addAndMakeVisible (l);
        }
        auto& choice = *static_cast<juce::RangedAudioParameter*> (params[11]);
        shape.addItemList ({ "Tube", "Waveshape", "Sine" }, 1);
        addAndMakeVisible (shape);
        shapeLink = std::make_unique<juce::ComboBoxParameterAttachment> (choice, shape);
        freeze.setClickingTogglesState (true);
        addAndMakeVisible (freeze);
        freezeLink = std::make_unique<juce::ButtonParameterAttachment> (
            *static_cast<juce::RangedAudioParameter*> (params[12]), freeze);
        setSize (760, 640);
        startTimerHz (30);
    }
    ~CaliburnEditor() override { setLookAndFeel (nullptr); }

    void paint (juce::Graphics& g) override
    {
        g.fillAll (juce::Colour (0xff1c1c1c));
        g.setColour (juce::Colours::white);
        g.setFont (juce::Font (juce::FontOptions (34.0f, juce::Font::bold | juce::Font::italic)));
        g.drawText ("CALIBURN", 20, 8, 300, 44, juce::Justification::centredLeft);
        for (int x = 250; x < 740; x += 22)
            g.drawLine ((float) x, 40, (float) x + 12, 18, 7);
        drawBlades (g);
    }

    void resized() override
    {
        labels[0].setBounds (20, 340, 90, 34);  sliders[0].setBounds (110, 340, 630, 34);
        for (int i = 1; i < 10; ++i)
        {
            const int col = (i - 1) % 5, row = (i - 1) / 5, x = 20 + col * 144, y = 384 + row * 108;
            labels[(size_t) i].setBounds (x, y, 144, 18);
            sliders[(size_t) i].setBounds (x, y + 18, 144, 86);
        }
        shape.setBounds (610, 514, 110, 26);  freeze.setBounds (610, 552, 110, 30);
        labels[10].setBounds (20, 598, 110, 30);  sliders[10].setBounds (130, 598, 610, 30);
    }

private:
    void timerCallback() override
    {
        for (size_t i = 0; i < bands.size(); ++i)
        {
            const float target = juce::jlimit (0.0f, 1.0f, std::sqrt (proc.bandLevel (i) * 4.0f));
            bands[i] += (target - bands[i]) * (target > bands[i] ? 0.6f : 0.15f);
        }
        repaint (screen);
    }

    void drawBlades (juce::Graphics& g)
    {
        juce::Graphics::ScopedSaveState save (g);
        g.reduceClipRegion (screen);
        g.setColour (juce::Colours::black); g.fillRect (screen);
        const auto c = screen.getCentre().toFloat();
        const float forge = (float) sliders[0].getValue() / 100.0f;
        const float harm  = (float) sliders[2].getValue() - 1.0f;
        const float burn  = (float) sliders[6].getValue() / 100.0f;
        juce::Random grain (7);

        for (int i = 0; i < 14; ++i)
        {
            const float v = bands[(size_t) i], len = 125 + v * 200, wd = 6 + v * 11;
            const float a = -1.5708f + std::pow ((i + 0.5f) / 14.0f, 1.0f + harm * 2.5f) * 3.14159f;
            const float squashed = std::atan2 (std::sin (a) * 0.45f, std::cos (a));
            for (float angle : { squashed, 3.14159f - squashed })
            {
                juce::Path blade;
                blade.startNewSubPath (14, 0);
                blade.lineTo (len * 0.2f, wd * 1.6f); blade.lineTo (len * 0.3f, wd * 0.6f);
                blade.lineTo (len * 0.7f, wd * 0.7f); blade.lineTo (len, 0);
                blade.lineTo (len * 0.7f, -wd * 0.7f); blade.lineTo (len * 0.3f, -wd * 0.6f);
                blade.lineTo (len * 0.2f, -wd * 1.6f); blade.closeSubPath();
                const auto turn = juce::AffineTransform::rotation (angle).translated (c.x, c.y);
                blade.applyTransform (turn);

                juce::ColourGradient chrome (juce::Colours::white, c.x - 60, c.y - 90,
                                             juce::Colour (0xff333333), c.x + 60, c.y + 90, false);
                chrome.addColour (0.45, juce::Colour (0xffeeeeee));
                chrome.addColour (0.55, juce::Colour (0xff222222));
                g.setGradientFill (chrome);
                g.setOpacity (1.0f - forge * 0.65f);
                g.fillPath (blade);
                g.setColour (juce::Colours::white.withAlpha (0.25f + forge * 0.65f));
                g.strokePath (blade, juce::PathStrokeType (0.8f));

                for (int n = 0; n < (int) (burn * v * 40); ++n)
                {
                    auto q = juce::Point<float> (len * (0.15f + grain.nextFloat() * 0.75f),
                                                 (grain.nextFloat() - 0.5f) * wd).transformedBy (turn);
                    g.setColour (juce::Colours::black);
                    g.fillEllipse (q.x - 2, q.y - 2, 3 + grain.nextFloat() * 3, 3);
                }
            }
        }
        g.setColour (juce::Colours::white); g.fillEllipse (c.x - 8, c.y - 8, 16, 16);
    }

    Caliburn& proc;
    ChromeLook look;
    const juce::Rectangle<int> screen { 20, 58, 720, 272 };
    std::array<juce::Slider, 11> sliders;
    std::array<juce::Label, 11> labels;
    std::array<float, 14> bands {};
    juce::OwnedArray<juce::SliderParameterAttachment> links;
    juce::ComboBox shape;
    juce::TextButton freeze { "Freeze" };
    std::unique_ptr<juce::ComboBoxParameterAttachment> shapeLink;
    std::unique_ptr<juce::ButtonParameterAttachment> freezeLink;
};
