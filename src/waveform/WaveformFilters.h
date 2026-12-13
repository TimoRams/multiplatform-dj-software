#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace waveform::filters {

// Two-pole Butterworth sections at 180 Hz and 3 kHz. The mid band
// cascades the low high-pass and upper low-pass; the high band uses the
// upper high-pass directly. These are measurements, not a resynthesis bank.
struct Biquad {
    float b0, b1, b2, a1, a2;

    static Biquad butterworth(double sampleRate, double cutoff, bool highPass)
    {
        const double omega = 2.0 * std::numbers::pi
            * std::min(cutoff / sampleRate, 0.45);
        const double cosine = std::cos(omega);
        const double inverse = 1.0 / (1.0 + std::sin(omega) / std::sqrt(2.0));
        const auto edge = static_cast<float>(
            (1.0 + (highPass ? cosine : -cosine)) * 0.5 * inverse);
        return {edge, (highPass ? -2.0f : 2.0f) * edge, edge,
                static_cast<float>(-2.0 * cosine * inverse),
                static_cast<float>(2.0 * inverse - 1.0)};
    }

    struct Delay {
        float first = 0.0f;
        float second = 0.0f;
    };

    float process(float input, Delay& delay) const noexcept
    {
        const float output = b0 * input + delay.first;
        delay.first = b1 * input - a1 * output + delay.second;
        delay.second = b2 * input - a2 * output;
        return output;
    }
};

struct BandCoefficients {
    Biquad bass, midHighPass, midLowPass, treble;

    static BandCoefficients forSampleRate(double rate)
    {
        return {Biquad::butterworth(rate, 180.0, false),
                Biquad::butterworth(rate, 180.0, true),
                Biquad::butterworth(rate, 3000.0, false),
                Biquad::butterworth(rate, 3000.0, true)};
    }
};

struct FiltState {
    struct Channel {
        Biquad::Delay bass, midHighPass, midLowPass, treble;
    };
    std::array<Channel, 8> channels{};
};

} // namespace waveform::filters
