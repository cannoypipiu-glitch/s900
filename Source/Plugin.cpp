#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

static const char* kName  = "S900 FX";   // troque o nome aqui
static const char* ids[]    = { "rate", "lpf", "low", "high" };
static const char* labels[] = { "SAMPLE RATE", "LOW PASS", "LOW BOOST", "HIGH BOOST" };

using APVTS = juce::AudioProcessorValueTreeState;

static APVTS::ParameterLayout makeLayout()
{
    APVTS::ParameterLayout l;
    auto add = [&l] (int i, float lo, float hi, float mid, float def)
    {
        juce::NormalisableRange<float> r (lo, hi);
        r.setSkewForCentre (mid);
        l.add (std::make_unique<juce::AudioParameterFloat> (juce::ParameterID { ids[i], 1 }, labels[i], r, def));
    };
    add (0, 4000, 40000, 16000, 40000);
    add (1, 20, 20000, 1500, 20000);
    add (2, 0, 12, 6, 0);
    add (3, 0, 12, 6, 0);
    return l;
}

class S900Processor : public juce::AudioProcessor
{
public:
    S900Processor() : AudioProcessor (BusesProperties()
        .withInput ("In", juce::AudioChannelSet::stereo())
        .withOutput ("Out", juce::AudioChannelSet::stereo())) {}

    APVTS params { *this, nullptr, "S900", makeLayout() };
    int selected = 0;

    void prepareToPlay (double sr, int block) override
    {
        fs = sr;
        juce::dsp::ProcessSpec spec { sr, (juce::uint32) block, 2 };
        for (auto* f : { &aa1, &aa2, &lp1, &lp2 }) { f->prepare (spec); f->reset(); }
        updateShelves();
        for (int c = 0; c < 2; ++c) { low[c].reset(); high[c].reset(); held[c] = 0; }
        phase = 1.0;
    }
    void releaseResources() override {}

    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        auto out = b.getMainOutputChannelSet();
        return out == b.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    void processBlock (juce::AudioBuffer<float>& buf, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        const double rate = juce::jmin ((double) value (0), fs);
        const float top = (float) fs * 0.45f;
        for (auto* f : { &aa1, &aa2 }) f->setCutoffFrequency (juce::jmin ((float) rate * 0.4f, top));
        for (auto* f : { &lp1, &lp2 }) f->setCutoffFrequency (juce::jmin (value (1), top));
        updateShelves();

        const int chans = juce::jmin (2, buf.getNumChannels());
        for (int n = 0; n < buf.getNumSamples(); ++n)
        {
            phase += rate / fs;
            const bool take = phase >= 1.0;
            if (take) phase -= std::floor (phase);

            for (int c = 0; c < chans; ++c)
            {
                float x = aa2.processSample (c, aa1.processSample (c, buf.getSample (c, n)));
                if (take)   // amostra e quantiza em 12 bits
                    held[c] = juce::jlimit (-2048.0f, 2047.0f, std::round (x * 2048.0f)) / 2048.0f;
                float y = lp2.processSample (c, lp1.processSample (c, held[c]));
                y = high[c].processSample (low[c].processSample (y));
                buf.setSample (c, n, y);
            }
        }
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return kName; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& data) override
    {
        if (auto xml = params.copyState().createXml()) copyXmlToBinary (*xml, data);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            params.replaceState (juce::ValueTree::fromXml (*xml));
    }

    float value (int i) const { return params.getRawParameterValue (ids[i])->load(); }

private:
    void updateShelves()
    {
        using C = juce::dsp::IIR::ArrayCoefficients<float>;
        for (int c = 0; c < 2; ++c)
        {
            *low[c].coefficients  = C::makeLowShelf (fs, 150.0f, 0.707f, juce::Decibels::decibelsToGain (value (2)));
            *high[c].coefficients = C::makeHighShelf (fs, 4000.0f, 0.707f, juce::Decibels::decibelsToGain (value (3)));
        }
    }
    double fs = 44100, phase = 1.0;
    float held[2] {};
    juce::dsp::StateVariableTPTFilter<float> aa1, aa2, lp1, lp2;
    juce::dsp::IIR::Filter<float> low[2], high[2];
};

static juce::Font mono (float h)
{
    return juce::Font (juce::FontOptions (juce::Font::getDefaultMonospacedFontName(), h, juce::Font::bold));
}

struct Look : juce::LookAndFeel_V4
{
    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider&) override
    {
        auto area = juce::Rectangle<int> (x, y, w, h).toFloat();
        auto c = area.getCentre();
        const float angle = start + pos * (end - start);

        for (int i = 0; i <= 10; ++i)   // escala em volta do knob
        {
            const float a = start + (float) i / 10.0f * (end - start);
            g.setColour (juce::Colour (a <= angle + 0.01f ? 0xffc4502f : 0xff9a9185));
            g.drawLine ({ c.getPointOnCircumference (area.getWidth() * 0.43f, a),
                          c.getPointOnCircumference (area.getWidth() * 0.49f, a) }, 2.0f);
        }

        auto r = area.reduced (area.getWidth() * 0.13f);
        juce::Path circle;
        circle.addEllipse (r);
        juce::DropShadow (juce::Colours::black.withAlpha (0.4f), 10, { 0, 5 }).drawForPath (g, circle);
        g.setGradientFill ({ juce::Colour (0xfff4f3ef), r.getTopLeft(),
                             juce::Colour (0xff85827c), r.getBottomRight(), false });
        g.fillEllipse (r);
        auto cap = r.reduced (7);
        g.setGradientFill ({ juce::Colour (0xffb5b2ac), cap.getTopLeft(),
                             juce::Colour (0xffe6e4df), cap.getBottomRight(), false });
        g.fillEllipse (cap);
        g.setColour (juce::Colour (0xff2b241f));
        g.drawLine ({ c.getPointOnCircumference (cap.getWidth() * 0.18f, angle),
                      c.getPointOnCircumference (cap.getWidth() * 0.44f, angle) }, 3.5f);
    }

    void drawButtonBackground (juce::Graphics& g, juce::Button& b, const juce::Colour&,
                               bool over, bool down) override
    {
        auto r = b.getLocalBounds().toFloat().reduced (3, 4).translated (0, down ? 2.0f : 0.0f);
        juce::Path p;
        p.addRoundedRectangle (r, 5);
        juce::DropShadow (juce::Colours::black.withAlpha (0.3f), down ? 2 : 6, { 0, down ? 1 : 3 }).drawForPath (g, p);
        g.setGradientFill ({ juce::Colour (over ? 0xffffffff : 0xfffbf7ef), 0, r.getY(),
                             juce::Colour (0xffdcd3c4), 0, r.getBottom(), false });
        g.fillPath (p);
        g.setColour (juce::Colour (0xffb3a999));
        g.strokePath (p, juce::PathStrokeType (1.0f));
    }
};

class S900Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit S900Editor (S900Processor& p) : AudioProcessorEditor (p), proc (p)
    {
        setLookAndFeel (&look);
        knob.setSliderStyle (juce::Slider::RotaryVerticalDrag);
        knob.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        addAndMakeVisible (knob);
        for (int i = 0; i < 4; ++i)
        {
            addAndMakeVisible (buttons[i]);
            buttons[i].onClick = [this, i] { select (i); };
        }
        select (proc.selected);
        setSize (780, 350);
        startTimerHz (30);
    }
    ~S900Editor() override { setLookAndFeel (nullptr); }

    void resized() override
    {
        knob.setBounds (658, 68, 110, 110);
        for (int i = 0; i < 4; ++i) buttons[i].setBounds (30 + i * 158, 274, 138, 34);
    }

    void paint (juce::Graphics& g) override
    {
        const auto ink = juce::Colour (0xff2b241f);
        g.setGradientFill ({ juce::Colour (0xffebe5da), 0, 0, juce::Colour (0xffcbc2b4), 0, 350, false });
        g.fillAll();

        for (float x : { 12.0f, 768.0f })       // parafusos
            for (float y : { 12.0f, 338.0f })
            {
                g.setColour (juce::Colour (0xff8f877b));
                g.fillEllipse (x - 4, y - 4, 8, 8);
                g.setColour (ink.withAlpha (0.6f));
                g.drawLine (x - 2.5f, y + 2.5f, x + 2.5f, y - 2.5f, 1.2f);
            }

        g.setColour (ink);
        g.setFont (juce::Font (juce::FontOptions (26.0f, juce::Font::bold | juce::Font::italic)));
        g.drawText (kName, 26, 16, 300, 30, juce::Justification::centredLeft);
        g.setColour (juce::Colour (0xffc4502f));
        g.fillRect (26, 49, 92, 3);
        g.setColour (ink.withAlpha (0.55f));
        g.setFont (mono (12.0f));
        g.drawText ("12-BIT SAMPLING FX", 342, 30, 300, 16, juce::Justification::centredRight);

        juce::Rectangle<float> bezel (24, 62, 618, 130), lcd = bezel.reduced (7);
        g.setColour (juce::Colour (0xff3a342f));
        g.fillRoundedRectangle (bezel, 8);
        g.setGradientFill ({ juce::Colour (0xff10231a), 0, lcd.getY(), juce::Colour (0xff1f3a2a), 0, lcd.getBottom(), false });
        g.fillRoundedRectangle (lcd, 4);
        g.setColour (juce::Colours::black.withAlpha (0.15f));
        for (int y = (int) lcd.getY(); y < (int) lcd.getBottom(); y += 3)
            g.fillRect (lcd.getX(), (float) y, lcd.getWidth(), 1.0f);

        const int sel = proc.selected;
        const float v = proc.value (sel);
        juce::String text = juce::String (labels[sel]) + ": "
            + (sel < 2 ? juce::String (juce::roundToInt (v)) + " Hz" : "+" + juce::String (v, 1) + " dB");
        const auto green = juce::Colour (0xff9fe8b0);
        g.setFont (mono (26.0f));
        g.setColour (green.withAlpha (0.2f));   // brilho do LCD
        g.drawText (text, 46, 92, 570, 40, juce::Justification::centredLeft);
        g.setColour (green);
        g.drawText (text, 45, 91, 570, 40, juce::Justification::centredLeft);

        const float amount = proc.params.getParameter (ids[sel])->getValue();
        for (int i = 0; i < 40; ++i)            // barra de nivel
        {
            g.setColour (green.withAlpha ((float) i < amount * 40.0f ? 0.9f : 0.12f));
            g.fillRect (46 + i * 14, 148, 10, 16);
        }

        g.setFont (mono (14.0f));
        for (int i = 0; i < 4; ++i)
        {
            g.setColour (ink);
            g.drawText (labels[i], 30 + i * 158, 220, 138, 20, juce::Justification::centred);
            juce::Rectangle<float> led (89.0f + (float) i * 158.0f, 249, 20, 9);
            if (i == sel)
            {
                g.setColour (juce::Colours::red.withAlpha (0.25f));
                g.fillRoundedRectangle (led.expanded (4), 5);
            }
            g.setColour (juce::Colour (i == sel ? 0xffe21b12 : 0xff4a302c));
            g.fillRoundedRectangle (led, 2);
        }
    }

private:
    void select (int i)
    {
        attach.reset();
        proc.selected = i;
        attach = std::make_unique<APVTS::SliderAttachment> (proc.params, ids[i], knob);
        repaint();
    }
    void timerCallback() override { repaint(); }

    S900Processor& proc;
    Look look;
    juce::Slider knob;
    juce::TextButton buttons[4];
    std::unique_ptr<APVTS::SliderAttachment> attach;
};

juce::AudioProcessorEditor* S900Processor::createEditor() { return new S900Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new S900Processor(); }
