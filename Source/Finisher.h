#pragma once
#include <juce_dsp/juce_dsp.h>

// TPT state-variable filter (bell, shelves, band-pass)
struct Svf
{
    enum Type { bell, lowShelf, highShelf, bandPass };
    float a1 = 0, a2 = 0, a3 = 0, m0 = 1, m1 = 0, m2 = 0, s1[2] {}, s2[2] {};

    void set (Type type, double sr, double hz, double q, double db)
    {
        const double A = std::pow (10.0, db / 40.0);
        double g = std::tan (juce::MathConstants<double>::pi * juce::jmin (hz, sr * 0.45) / sr);
        double k = 1.0 / q;
        if (type == bell)      k /= A;
        if (type == lowShelf)  g /= std::sqrt (A);
        if (type == highShelf) g *= std::sqrt (A);
        a1 = (float) (1.0 / (1.0 + g * (g + k)));
        a2 = (float) g * a1;
        a3 = (float) g * a2;
        if (type == bell)      { m0 = 1; m1 = (float) (k * (A * A - 1)); m2 = 0; }
        if (type == lowShelf)  { m0 = 1; m1 = (float) (k * (A - 1)); m2 = (float) (A * A - 1); }
        if (type == highShelf) { m0 = (float) (A * A); m1 = (float) (k * (1 - A) * A); m2 = (float) (1 - A * A); }
        if (type == bandPass)  { m0 = 0; m1 = (float) k; m2 = 0; }
    }
    float tick (int c, float x)
    {
        const float v3 = x - s2[c];
        const float v1 = a1 * s1[c] + a2 * v3;
        const float v2 = s2[c] + a2 * s1[c] + a3 * v3;
        s1[c] = 2 * v1 - s1[c];
        s2[c] = 2 * v2 - s2[c];
        return m0 * x + m1 * v1 + m2 * v2;
    }
};

// Dynamic cuts -> tone EQ -> safety limiter
struct Finisher
{
    static constexpr int bands = 4;   // mud, box, harsh, sibilance
    static constexpr double freq[bands] = { 280, 700, 3500, 7500 };
    static constexpr double q[bands]   = { 1.4, 1.6, 1.8, 2.0 };
    Svf detect[bands], cut[bands], low, mid, high;
    float env[bands] {}, broad = 0, limit = 1, atk = 0, rel = 0, limRel = 0;
    double sr = 44100;
    int counter = 0;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        *this = {};
        sr = sampleRate;
        atk = 1.0f - (float) std::exp (-1.0 / (0.003 * sr));
        rel = 1.0f - (float) std::exp (-1.0 / (0.08 * sr));
        limRel = 1.0f - (float) std::exp (-1.0 / (0.06 * sr));
        for (int b = 0; b < bands; ++b)
        {
            detect[b].set (Svf::bandPass, sr, freq[b], q[b], 0);
            cut[b].set (Svf::bell, sr, freq[b], q[b], 0);
        }
    }

    void process (juce::dsp::AudioBlock<float> block, float resonance, float deess,
                  float lowDb, float midDb, float highDb, bool limiterOn)
    {
        low.set  (Svf::lowShelf,  sr, 110,   0.7, lowDb);
        mid.set  (Svf::bell,      sr, 1800,  0.8, midDb);
        high.set (Svf::highShelf, sr, 10000, 0.7, highDb);
        const int channels = (int) juce::jmin ((size_t) 2, block.getNumChannels());
        const float ceiling = 0.966f;   // -0.3 dBFS sample peak

        for (int i = 0; i < (int) block.getNumSamples(); ++i)
        {
            float x[2] = {};
            float mono = 0;
            for (int c = 0; c < channels; ++c)
            {
                x[c] = block.getSample (c, i);
                mono += x[c] / (float) channels;
            }

            broad += (std::abs (mono) > broad ? atk : rel) * (std::abs (mono) - broad);
            for (int b = 0; b < bands; ++b)
            {
                const float v = std::abs (detect[b].tick (0, mono));
                env[b] += (v > env[b] ? atk : rel) * (v - env[b]);
            }

            if ((counter++ & 15) == 0)
                for (int b = 0; b < bands; ++b)
                {
                    // cut only when a band sticks out against the whole signal
                    const float amount = b == 3 ? deess : resonance;
                    const float excess = juce::Decibels::gainToDecibels (env[b], -100.0f)
                                       - juce::Decibels::gainToDecibels (broad, -100.0f) + 12.0f;
                    const float db = broad > 0.003f ? juce::jlimit (0.0f, 12.0f, excess * amount) : 0.0f;
                    cut[b].set (Svf::bell, sr, freq[b], q[b], -db);
                }

            float peak = 0;
            for (int c = 0; c < channels; ++c)
            {
                for (int b = 0; b < bands; ++b)
                    x[c] = cut[b].tick (c, x[c]);
                x[c] = high.tick (c, mid.tick (c, low.tick (c, x[c])));
                peak = juce::jmax (peak, std::abs (x[c]));
            }

            const float need = peak > ceiling ? ceiling / peak : 1.0f;
            limit = need < limit ? need : limit + limRel * (need - limit);

            for (int c = 0; c < channels; ++c)
                block.setSample (c, i, limiterOn ? x[c] * limit : x[c]);
        }
    }
};
