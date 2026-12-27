#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>

using APVTS = juce::AudioProcessorValueTreeState;

class Privileged : public juce::AudioProcessor
{
public:
    APVTS state { *this, nullptr, "STATE", layout() };
    std::atomic<float> meterGR { 0.0f };

    Privileged() : AudioProcessor (BusesProperties()
        .withInput ("In", juce::AudioChannelSet::stereo(), true)
        .withOutput ("Out", juce::AudioChannelSet::stereo(), true)) {}

    static APVTS::ParameterLayout layout()
    {
        using F = juce::AudioParameterFloat;
        auto id = [] (const char* s) { return juce::ParameterID { s, 1 }; };
        APVTS::ParameterLayout l;
        l.add (std::make_unique<F> (id ("input"),   "Input",   juce::NormalisableRange<float> (0, 48, 0.1f), 18.0f));
        l.add (std::make_unique<F> (id ("output"),  "Output",  juce::NormalisableRange<float> (-36, 24, 0.1f), 0.0f));
        // 1 = slowest, 7 = fastest, as on the classic hardware
        l.add (std::make_unique<F> (id ("attack"),  "Attack",  juce::NormalisableRange<float> (1, 7, 0.01f), 3.0f));
        l.add (std::make_unique<F> (id ("release"), "Release", juce::NormalisableRange<float> (1, 7, 0.01f), 5.0f));
        l.add (std::make_unique<juce::AudioParameterChoice> (id ("ratio"), "Ratio",
               juce::StringArray { "4:1", "8:1", "12:1", "20:1", "ALL" }, 0));
        l.add (std::make_unique<F> (id ("mix"),     "Mix",     juce::NormalisableRange<float> (0, 100, 1), 100.0f));
        l.add (std::make_unique<F> (id ("schpf"), "SC HPF", juce::NormalisableRange<float> (20, 300, 1, 0.5f), 20.0f));
        l.add (std::make_unique<F> (id ("iron"),  "Iron",   juce::NormalisableRange<float> (0, 100, 1), 50.0f));
        return l;
    }

    bool isBusesLayoutSupported (const BusesLayout& b) const override
    {
        auto out = b.getMainOutputChannelSet();
        return out == b.getMainInputChannelSet()
            && (out == juce::AudioChannelSet::mono() || out == juce::AudioChannelSet::stereo());
    }

    void prepareToPlay (double sr, int block) override
    {
        maxBlock = juce::jmax (1, block);
        channels = juce::jmax (1, getTotalNumInputChannels());
        os = std::make_unique<juce::dsp::Oversampling<float>> ((size_t) channels, 2,
                 juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true, true);
        os->initProcessing ((size_t) maxBlock);
        const int latency = juce::roundToInt (os->getLatencyInSamples());
        setLatencySamples (latency);

        dryDelay.prepare ({ sr, (juce::uint32) maxBlock, (juce::uint32) channels });
        dryDelay.setDelay ((float) latency);
        dry.setSize (channels, maxBlock);

        rate = sr * 4.0;
        env = slowEnv = gate = 0.0f;
        for (int c = 0; c < 2; ++c) scState[c] = lowState[c] = hfState[c] = 0.0f;
        lowA = onePole (110.0);  hfA = onePole (28000.0);
        dcX[0] = dcX[1] = dcY[0] = dcY[1] = 0.0f;
        dcR = (float) std::exp (-juce::MathConstants<double>::twoPi * 5.0 / rate);
        inGain.reset (rate, 0.02);  outGain.reset (rate, 0.02);  mix.reset (rate, 0.02);
        inGain.setCurrentAndTargetValue (gain ("input"));
        outGain.setCurrentAndTargetValue (gain ("output"));
        mix.setCurrentAndTargetValue (value ("mix") * 0.01f);
    }

    void releaseResources() override {}

    void processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&) override
    {
        juce::ScopedNoDenormals noDenormals;
        juce::dsp::AudioBlock<float> all (buffer);
        auto main = all.getSubsetChannelBlock (0, (size_t) channels);

        // FL Studio sends variable block sizes, so process in safe chunks
        for (size_t pos = 0; pos < main.getNumSamples(); pos += (size_t) maxBlock)
            process (main.getSubBlock (pos, juce::jmin ((size_t) maxBlock, main.getNumSamples() - pos)));
    }

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "PRIVILEGED"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}

    void getStateInformation (juce::MemoryBlock& dest) override
    {
        if (auto xml = state.copyState().createXml())
            copyXmlToBinary (*xml, dest);
    }
    void setStateInformation (const void* data, int size) override
    {
        if (auto xml = getXmlFromBinary (data, size))
            state.replaceState (juce::ValueTree::fromXml (*xml));
    }

private:
    float value (const char* id) const { return state.getRawParameterValue (id)->load(); }
    float gain (const char* id) const  { return juce::Decibels::decibelsToGain (value (id)); }

    static float timeFor (float knob, float slow, float fast)
    {
        return slow * std::pow (fast / slow, (knob - 1.0f) / 6.0f);
    }

    float onePole (double hz) const
    {
        return 1.0f - (float) std::exp (-juce::MathConstants<double>::twoPi * hz / rate);
    }

    void process (juce::dsp::AudioBlock<float> block)
    {
        const int n = (int) block.getNumSamples();

        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < n; ++i)
            {
                dryDelay.pushSample (c, block.getSample (c, i));
                dry.setSample (c, i, dryDelay.popSample (c));
            }

        const int ratioIndex = (int) value ("ratio");
        const bool allButtons = ratioIndex == 4;
        const float ratios[]     = { 4, 8, 12, 20, 20 };
        const float thresholds[] = { -24, -22, -20, -18, -26 };
        const float k = ratios[ratioIndex] - 1.0f;   // feedback loop gain
        const float threshold = thresholds[ratioIndex];

        const float attack  = timeFor (value ("attack"), 800.0e-6f, 20.0e-6f);
        const float release = timeFor (value ("release"), 1.1f, 0.05f);
        const float aA = 1.0f - std::exp (-1.0f / (float) (attack * rate));
        const float aR = 1.0f - std::exp (-1.0f / (float) (release * rate));
        const float iron = value ("iron") * 0.01f;
        const float scA = onePole (value ("schpf"));
        // program-dependent release: long or dense compression charges a slower stage
        const float aSlowUp = 1.0f - std::exp (-1.0f / (float) (0.15 * rate));
        const float aSlowDown = 1.0f - std::exp (-1.0f / (float) (release * 6.0 * rate));
        // ALL mode: the detector is briefly late, so transients punch through
        const float aGate = 1.0f - std::exp (-1.0f / (float) (0.00025 * rate));

        inGain.setTargetValue (gain ("input"));
        outGain.setTargetValue (gain ("output"));
        mix.setTargetValue (value ("mix") * 0.01f);

        auto up = os->processSamplesUp (block);
        float peakGR = 0.0f;

        std::vector<float>& m = mixRamp;
        m.resize ((size_t) n);

        for (int i = 0; i < (int) up.getNumSamples(); ++i)
        {
            const float in = inGain.getNextValue(), out = outGain.getNextValue(), wet = mix.getNextValue();
            if ((i & 3) == 0) m[(size_t) (i >> 2)] = wet;

            float x[2] = {}, level = 0.0f;   // stereo-linked detector
            for (int c = 0; c < channels; ++c)
            {
                x[c] = up.getSample (c, i) * in;
                // input transformer: lows saturate first
                lowState[c] += lowA * (x[c] - lowState[c]);
                const float low = lowState[c];
                x[c] += iron * (std::tanh (low * 1.4f) / 1.4f - low);
                // sidechain high-pass (detector only)
                scState[c] += scA * (x[c] - scState[c]);
                level = juce::jmax (level, std::abs (x[c] - scState[c]));
            }

            // Soft-knee feedback detector, solved implicitly so it stays stable at 20us
            const float raw = juce::Decibels::gainToDecibels (level, -120.0f) - threshold;
            const float knee = allButtons ? 2.0f : 6.0f;
            float shaped = raw;                       // level above threshold after the knee
            if (raw - env < knee * 0.5f)
            {
                const float t = juce::jmax (0.0f, raw - env + knee * 0.5f);
                shaped = env + t * t / (2.0f * knee);
            }

            float attackCoeff = aA;
            if (allButtons)
            {
                gate += aGate * ((shaped * k > env * (k + 1.0f) ? 1.0f : 0.0f) - gate);
                attackCoeff *= 0.15f + 0.85f * gate;
            }

            if (shaped > 0.0f && k * shaped > (k + 1.0f) * env)
                env = (env + attackCoeff * k * shaped) / (1.0f + attackCoeff * (k + 1.0f));
            else
                env -= aR * juce::jmax (0.0f, env - slowEnv * 0.7f);

            slowEnv += (env > slowEnv ? aSlowUp : aSlowDown) * (env - slowEnv);
            env = juce::jmax (env, slowEnv * 0.7f);

            peakGR = juce::jmax (peakGR, env);
            const float g = juce::Decibels::decibelsToGain (-env);

            // FET distortion grows with the amount of gain reduction
            const float bias = 0.04f + 0.01f * juce::jmin (env, 20.0f) * (0.4f + iron) + (allButtons ? 0.15f : 0.0f);
            const float offset = std::tanh (bias);
            const float norm = 1.0f / (1.0f - offset * offset);

            for (int c = 0; c < channels; ++c)
            {
                float y = (std::tanh (x[c] * g + bias) - offset) * norm;
                // output transformer: gentle top-end rounding
                hfState[c] += hfA * (y - hfState[c]);
                y += iron * (hfState[c] - y);
                const float hp = y - dcX[c] + dcR * dcY[c];
                dcX[c] = y;  dcY[c] = hp;
                up.setSample (c, i, hp * out);
            }
        }

        os->processSamplesDown (block);

        for (int c = 0; c < channels; ++c)
            for (int i = 0; i < n; ++i)
                block.setSample (c, i, block.getSample (c, i) * m[(size_t) i]
                                     + dry.getSample (c, i) * (1.0f - m[(size_t) i]));

        meterGR.store (peakGR);
    }

    std::unique_ptr<juce::dsp::Oversampling<float>> os;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelay { 4096 };
    juce::AudioBuffer<float> dry;
    std::vector<float> mixRamp = std::vector<float> (16384);
    juce::SmoothedValue<float> inGain, outGain, mix;
    double rate = 176400.0;
    int maxBlock = 512, channels = 2;
    float env = 0, slowEnv = 0, gate = 0, lowA = 0, hfA = 0, scState[2] {}, lowState[2] {}, hfState[2] {}, dcR = 0.999f, dcX[2] {}, dcY[2] {};
};

namespace col
{
    const juce::Colour wine (0xff3a1420), wineDark (0xff220a12), brass (0xffcfa968),
                       cream (0xfff3e7cc), ink (0xff241a14), red (0xffb8362a);
}

struct BrassLook : juce::LookAndFeel_V4
{
    BrassLook()
    {
        setColour (juce::TextButton::buttonColourId, col::wineDark);
        setColour (juce::TextButton::buttonOnColourId, col::brass);
        setColour (juce::TextButton::textColourOffId, col::cream);
        setColour (juce::TextButton::textColourOnId, col::ink);
        setColour (juce::BubbleComponent::backgroundColourId, col::cream);
        setColour (juce::TooltipWindow::textColourId, col::ink);
    }

    void drawRotarySlider (juce::Graphics& g, int x, int y, int w, int h, float pos,
                           float start, float end, juce::Slider&) override
    {
        const auto c = juce::Rectangle<int> (x, y, w, h).toFloat().getCentre();
        const float r = (float) juce::jmin (w, h) * 0.5f - 7.0f;

        g.setColour (col::brass);
        for (int i = 0; i <= 10; ++i)
        {
            const float a = start + (end - start) * (float) i / 10.0f;
            g.drawLine ({ c.getPointOnCircumference (r + 2.0f, a), c.getPointOnCircumference (r + 6.0f, a) }, 1.2f);
        }

        auto body = juce::Rectangle<float> (r * 2, r * 2).withCentre (c);
        g.setColour (juce::Colours::black.withAlpha (0.45f));
        g.fillEllipse (body.translated (0, 3));
        g.setGradientFill ({ juce::Colour (0xfff0d69c), body.getTopLeft(), juce::Colour (0xff7a5c2c), body.getBottomRight(), false });
        g.fillEllipse (body);
        auto cap = body.reduced (r * 0.22f);
        g.setGradientFill ({ juce::Colour (0xff3b3430), cap.getTopLeft(), juce::Colour (0xff0e0b0a), cap.getBottomRight(), false });
        g.fillEllipse (cap);

        const float a = start + pos * (end - start);
        g.setColour (col::cream);
        g.drawLine ({ c.getPointOnCircumference (r * 0.25f, a), c.getPointOnCircumference (r * 0.74f, a) }, 3.0f);
    }
};

class Editor : public juce::AudioProcessorEditor, private juce::Timer
{
public:
    explicit Editor (Privileged& pr) : AudioProcessorEditor (pr), p (pr)
    {
        setLookAndFeel (&look);
        const char* ids[] = { "input", "output", "attack", "release", "schpf", "iron", "mix" };
        for (int i = 0; i < 7; ++i)
        {
            auto& s = knobs[i];
            s.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
            s.setTextBoxStyle (juce::Slider::NoTextBox, false, 0, 0);
            s.setPopupDisplayEnabled (true, false, this);
            addAndMakeVisible (s);
            links[i] = std::make_unique<APVTS::SliderAttachment> (p.state, ids[i], s);
        }

        auto* param = p.state.getParameter ("ratio");
        ratioLink = std::make_unique<juce::ParameterAttachment> (*param, [this] (float v)
        {
            for (int i = 0; i < 5; ++i)
                ratios[i].setToggleState (i == (int) v, juce::dontSendNotification);
        });
        const char* text[] = { "4", "8", "12", "20", "ALL" };
        for (int i = 0; i < 5; ++i)
        {
            ratios[i].setButtonText (text[i]);
            ratios[i].onClick = [this, i] { ratioLink->setValueAsCompleteGesture ((float) i); };
            addAndMakeVisible (ratios[i]);
        }
        ratioLink->sendInitialUpdate();
        setSize (820, 380);
        startTimerHz (30);
    }

    ~Editor() override { setLookAndFeel (nullptr); }

    void paint (juce::Graphics& g) override
    {
        g.setGradientFill ({ col::wine, 0, 0, col::wineDark, 0, (float) getHeight(), false });
        g.fillAll();
        g.setColour (col::brass);
        g.drawRect (getLocalBounds().reduced (8), 2);

        for (auto pt : { juce::Point<float> (24, 24), { 796, 24 }, { 24, 356 }, { 796, 356 } })
        {
            g.setColour (col::brass);
            g.fillEllipse (juce::Rectangle<float> (12, 12).withCentre (pt));
            g.setColour (col::ink);
            g.drawLine (pt.x - 4, pt.y + 3, pt.x + 4, pt.y - 3, 2.0f);
        }

        g.setColour (col::cream);
        g.setFont (juce::FontOptions (30.0f, juce::Font::bold));
        g.drawText ("P R I V I L E G E D", 0, 16, getWidth(), 34, juce::Justification::centred);
        g.setColour (col::brass);
        g.setFont (juce::FontOptions (11.0f));
        g.drawText ("FET LIMITING AMPLIFIER", 0, 50, getWidth(), 14, juce::Justification::centred);

        // needle meter
        const juce::Rectangle<float> face (270, 74, 280, 156);
        g.setColour (col::brass);
        g.fillRoundedRectangle (face.expanded (5), 10);
        g.setColour (col::cream);
        g.fillRoundedRectangle (face, 7);
        const juce::Point<float> pivot (410, 232);
        g.setFont (juce::FontOptions (12.0f));
        for (int db : { 0, 3, 6, 10, 15, 20 })
        {
            const float a = angle ((float) db);
            g.setColour (db >= 10 ? col::red : col::ink);
            g.drawLine ({ pivot.getPointOnCircumference (110, a), pivot.getPointOnCircumference (120, a) }, 1.5f);
            auto t = pivot.getPointOnCircumference (134, a);
            g.drawText (juce::String (db), juce::Rectangle<float> (30, 14).withCentre (t), juce::Justification::centred);
        }
        g.setColour (col::ink);
        g.drawText ("GAIN REDUCTION  dB", 270, 172, 280, 16, juce::Justification::centred);
        g.setColour (col::red);
        g.drawLine ({ pivot.getPointOnCircumference (30, angle (needle)), pivot.getPointOnCircumference (116, angle (needle)) }, 2.0f);

        g.setColour (col::cream);
        g.setFont (juce::FontOptions (13.0f, juce::Font::bold));
        label (g, "INPUT", knobs[0]);   label (g, "OUTPUT", knobs[1]);
        label (g, "ATTACK", knobs[2]);  label (g, "RELEASE", knobs[3]);
        label (g, "SC HPF", knobs[4]);  label (g, "IRON", knobs[5]);
        label (g, "MIX", knobs[6]);
        g.drawText ("RATIO", 310, 240, 200, 16, juce::Justification::centred);
    }

    void resized() override
    {
        knobs[0].setBounds (60, 76, 150, 150);
        knobs[1].setBounds (610, 76, 150, 150);
        const int xs[] = { 50, 160, 560, 670 };
        knobs[2].setBounds (xs[0], 262, 90, 80);
        knobs[3].setBounds (xs[1], 262, 90, 80);
        knobs[5].setBounds (xs[2] + 20, 262, 90, 80);
        knobs[6].setBounds (xs[3], 262, 90, 80);
        knobs[4].setBounds (377, 298, 66, 54);
        for (int i = 0; i < 5; ++i)
            ratios[i].setBounds (285 + i * 51, 258, 46, 26);
    }

private:
    static float angle (float db)   // square-root scale: more room for small values
    {
        return -0.85f + 1.7f * std::sqrt (juce::jlimit (0.0f, 20.0f, db) / 20.0f);
    }

    static void label (juce::Graphics& g, const char* text, const juce::Component& c)
    {
        const int y = c.getHeight() > 100 ? c.getBottom() : (c.getHeight() < 60 ? c.getY() - 10 : c.getBottom() - 2);
        g.drawText (text, c.getX() - 10, y, c.getWidth() + 20, 14, juce::Justification::centred);
    }

    void timerCallback() override
    {
        const float target = p.meterGR.exchange (0.0f);
        needle += 0.35f * (target - needle);     // meter ballistics
        repaint (260, 64, 300, 176);
    }

    BrassLook look;
    Privileged& p;
    juce::Slider knobs[7];
    juce::TextButton ratios[5];
    std::unique_ptr<APVTS::SliderAttachment> links[7];
    std::unique_ptr<juce::ParameterAttachment> ratioLink;
    float needle = 0.0f;
};

juce::AudioProcessorEditor* Privileged::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Privileged(); }
