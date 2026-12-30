#include <juce_audio_utils/juce_audio_utils.h>
#include <juce_dsp/juce_dsp.h>
#include "Finisher.h"
#include "Tone.h"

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
        l.add (std::make_unique<F> (id ("input"),   "Input",   juce::NormalisableRange<float> (-36, 48, 0.1f), 18.0f));
        l.add (std::make_unique<F> (id ("output"),  "Output",  juce::NormalisableRange<float> (-36, 24, 0.1f), 0.0f));
        // 1 = slowest, 7 = fastest, as on the classic hardware
        l.add (std::make_unique<F> (id ("attack"),  "Attack",  juce::NormalisableRange<float> (1, 7, 0.01f), 3.0f));
        l.add (std::make_unique<F> (id ("release"), "Release", juce::NormalisableRange<float> (1, 7, 0.01f), 5.0f));
        l.add (std::make_unique<juce::AudioParameterChoice> (id ("ratio"), "Ratio",
               juce::StringArray { "4:1", "8:1", "12:1", "20:1", "ALL" }, 0));
        l.add (std::make_unique<F> (id ("mix"),     "Mix",     juce::NormalisableRange<float> (0, 100, 1), 100.0f));
        // evenly spaced panel marks: Off, 50, 80, 100, 150, 200 Hz
        const std::array<float, 6> hz { 20, 50, 80, 100, 150, 200 }, at { 0, 1.0f / 6, 1.0f / 3, 2.0f / 3, 5.0f / 6, 1 };
        juce::NormalisableRange<float> hpf (20.0f, 200.0f,
            [hz, at] (float, float, float x) { int i = 0; while (i < 4 && x > at[(size_t) i + 1]) ++i;
                return juce::jlimit (20.0f, 200.0f, juce::jmap (x, at[(size_t) i], at[(size_t) i + 1], hz[(size_t) i], hz[(size_t) i + 1])); },
            [hz, at] (float, float, float v) { int i = 0; while (i < 4 && v > hz[(size_t) i + 1]) ++i;
                return juce::jlimit (0.0f, 1.0f, juce::jmap (v, hz[(size_t) i], hz[(size_t) i + 1], at[(size_t) i], at[(size_t) i + 1])); });
        l.add (std::make_unique<F> (id ("schpf"), "SC HPF", hpf, 20.0f));
        l.add (std::make_unique<F> (id ("iron"),  "Iron",   juce::NormalisableRange<float> (0, 100, 1), 50.0f));
        for (auto name : { "reso", "deess" })
            l.add (std::make_unique<F> (id (name), name, juce::NormalisableRange<float> (0, 100, 1), 0.0f));
        for (auto name : { "low", "mid", "high" })
            l.add (std::make_unique<F> (id (name), name, juce::NormalisableRange<float> (-12, 12, 0.1f), 0.0f));
        l.add (std::make_unique<juce::AudioParameterBool> (id ("limiter"), "Limiter", true));
        l.add (std::make_unique<juce::AudioParameterChoice> (id ("style"), "Style",
               juce::StringArray { "AIR", "WARM", "FORWARD", "PUNCH", "SMOOTH" }, 0));
        l.add (std::make_unique<F> (id ("tone"), "Tone", juce::NormalisableRange<float> (0, 100, 1), 0.0f));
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

        finisher.prepare (sr);
        tone.prepare (sr);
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

        tone.process (block, (int) value ("style"), value ("tone") * 0.01f);
        finisher.process (block, value ("reso") * 0.01f, value ("deess") * 0.01f,
                          value ("low"), value ("mid"), value ("high"), value ("limiter") > 0.5f);
        meterGR.store (peakGR);
    }

    Finisher finisher;
    Tone tone;
    std::unique_ptr<juce::dsp::Oversampling<float>> os;
    juce::dsp::DelayLine<float, juce::dsp::DelayLineInterpolationTypes::None> dryDelay { 4096 };
    juce::AudioBuffer<float> dry;
    std::vector<float> mixRamp = std::vector<float> (16384);
    juce::SmoothedValue<float> inGain, outGain, mix;
    double rate = 176400.0;
    int maxBlock = 512, channels = 2;
    float env = 0, slowEnv = 0, gate = 0, lowA = 0, hfA = 0, scState[2] {}, lowState[2] {}, hfState[2] {}, dcR = 0.999f, dcX[2] {}, dcY[2] {};
};

#include "Editor.h"

juce::AudioProcessorEditor* Privileged::createEditor() { return new Editor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new Privileged(); }
