#pragma once
#include "Finisher.h"

// Five preset curves. Each has its own filters, so switching is a click-free crossfade.
struct Tone
{
    static constexpr int styles = 5, bands = 4;
    struct Band { Svf::Type type; double hz, q, db; };
    static constexpr Band curve[styles][bands] = {
        // AIR: open top, less mud
        { { Svf::bell, 300, 1.0, -2.0 }, { Svf::bell, 5000, 0.8, 1.5 }, { Svf::highShelf, 11000, 0.7, 5.0 }, { Svf::lowShelf, 80, 0.7, -1.0 } },
        // WARM: full low end, soft top
        { { Svf::lowShelf, 180, 0.7, 3.5 }, { Svf::bell, 600, 0.9, 1.0 }, { Svf::bell, 3500, 1.0, -1.5 }, { Svf::highShelf, 9000, 0.7, -2.0 } },
        // FORWARD: vocal to the front
        { { Svf::lowShelf, 120, 0.7, -2.5 }, { Svf::bell, 400, 1.2, -2.0 }, { Svf::bell, 2800, 0.9, 3.5 }, { Svf::highShelf, 10000, 0.7, 2.0 } },
        // PUNCH: kick and snap
        { { Svf::bell, 75, 1.1, 4.0 }, { Svf::bell, 350, 1.0, -3.0 }, { Svf::bell, 4500, 1.0, 2.5 }, { Svf::highShelf, 12000, 0.7, 1.0 } },
        // SMOOTH: tames harshness
        { { Svf::lowShelf, 150, 0.7, 1.0 }, { Svf::bell, 3200, 1.4, -3.0 }, { Svf::bell, 7000, 2.0, -2.5 }, { Svf::highShelf, 14000, 0.7, 2.0 } } };

    Svf filter[styles][bands];
    float weight[styles] {}, step = 0;
    double sr = 44100;
    int counter = 0;

    void prepare (double sampleRate)
    {
        sr = sampleRate;
        counter = 0;
        step = 1.0f - (float) std::exp (-16.0 / (0.03 * sr));
        for (int s = 0; s < styles; ++s)
        {
            weight[s] = 0;
            for (int b = 0; b < bands; ++b)
            {
                filter[s][b] = {};
                set (s, b);
            }
        }
    }

    void set (int s, int b)
    {
        const auto& c = curve[s][b];
        filter[s][b].set (c.type, sr, c.hz, c.q, c.db * weight[s]);
    }

    void process (juce::dsp::AudioBlock<float> block, int style, float amount)
    {
        const int channels = (int) juce::jmin ((size_t) 2, block.getNumChannels());
        for (int i = 0; i < (int) block.getNumSamples(); ++i)
        {
            if ((counter++ & 15) == 0)
                for (int s = 0; s < styles; ++s)
                {
                    weight[s] += step * ((s == style ? amount : 0.0f) - weight[s]);
                    for (int b = 0; b < bands; ++b)
                        set (s, b);
                }

            for (int c = 0; c < channels; ++c)
            {
                float x = block.getSample (c, i);
                for (int s = 0; s < styles; ++s)
                    for (int b = 0; b < bands; ++b)
                        x = filter[s][b].tick (c, x);
                block.setSample (c, i, x);
            }
        }
    }
};
