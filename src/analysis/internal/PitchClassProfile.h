#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <span>

namespace analysis::detail {

inline std::array<float, 12> pitchClassProfile(std::span<const float> magnitude,
                                               double binHz, bool logCompressed = false)
{
    std::array<float, 12> profile{};
    const int first = std::max(2, static_cast<int>(std::ceil(200.0 / binHz)));
    const int last = std::min(static_cast<int>(magnitude.size()) - 2,
                              static_cast<int>(3000.0 / binHz));
    if (first > last)
        return profile;
    const auto linear = [logCompressed](float x) { return logCompressed ? std::expm1(x) : x; };
    const float peak = linear(*std::max_element(magnitude.begin() + first, magnitude.begin() + last + 1));
    if (peak <= 0.001f)
        return profile;
    float total = 0.0f;
    for (int bin = first; bin <= last; ++bin) {
        if (magnitude[bin] <= magnitude[bin - 1] || magnitude[bin] < magnitude[bin + 1])
            continue;
        const float b = linear(magnitude[bin]);
        if (b < 0.15f * peak)
            continue;
        const float a = linear(magnitude[bin - 1]);
        const float c = linear(magnitude[bin + 1]);
        const float offset = std::clamp(0.5f * (a - c) / (a - 2 * b + c), -0.5f, 0.5f);
        const double note = 69.0 + 12.0 * std::log2((bin + offset) * binHz / 440.0);
        const int nearest = static_cast<int>(std::lround(note));
        const float weight = (b / peak) * (1.0f - static_cast<float>(std::abs(note - nearest)));
        profile[(nearest % 12 + 12) % 12] += weight;
        total += weight;
    }
    if (total > 0.0f)
        for (auto& value : profile)
            value /= total;
    return profile;
}

} // namespace analysis::detail
