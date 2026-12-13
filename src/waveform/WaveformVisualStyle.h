#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace waveform_visual {

// This is deliberately a rendering-only choice.  TrackData and the waveform
// cache keep neutral geometry/RMS/bass/mid/treble values and never need to be
// revisited when the user changes this setting.
enum class WaveformRenderStyle : std::uint8_t {
    Rgb = 0,
    EqColor = 1,
    ThreeBand = 2,
};

inline constexpr WaveformRenderStyle kDefaultRenderStyle
    = WaveformRenderStyle::Rgb;

// Bump this when the visual interpretation for an existing style changes.
// The style value is deliberately part of the revision, so a cached RGB tile
// can coexist with its 3-band counterpart and is reused on a switch back.
inline constexpr std::uint32_t kStyleAlgorithmRevision = 8;

[[nodiscard]] constexpr WaveformRenderStyle normalizeStyle(int value) noexcept
{
    switch (value) {
    case static_cast<int>(WaveformRenderStyle::EqColor):
        return WaveformRenderStyle::EqColor;
    case static_cast<int>(WaveformRenderStyle::ThreeBand):
        return WaveformRenderStyle::ThreeBand;
    default:
        return kDefaultRenderStyle;
    }
}

[[nodiscard]] constexpr std::uint32_t revision(
    WaveformRenderStyle style) noexcept
{
    return (kStyleAlgorithmRevision << 8U)
        | static_cast<std::uint32_t>(style);
}

struct BandEnergy final {
    float bass = 0.0f;
    float mid = 0.0f;
    float treble = 0.0f;
    float rms = 0.0f;
};

// Accumulate energy in power units across a time interval. No additional
// weighting by the mix peak, which would count kick attacks twice.
struct BandPower final {
    double bass = 0.0, mid = 0.0, treble = 0.0, rms = 0.0;
    double count = 0.0;

    void add(BandEnergy value, double weight = 1.0) noexcept
    {
        bass += value.bass * value.bass * weight;
        mid += value.mid * value.mid * weight;
        treble += value.treble * value.treble * weight;
        rms += value.rms * value.rms * weight;
        count += weight;
    }

    [[nodiscard]] BandEnergy amplitudes() const noexcept
    {
        if (count <= 0.0)
            return {};
        const auto finish = [this](double power) { return static_cast<float>(std::sqrt(power / count)); };
        return {finish(bass), finish(mid), finish(treble), finish(rms)};
    }
};

// Energy-domain estimate for cached lines outside the PCM window. The
// mixer uses -26 dB at full cut and +6 dB at full boost (no hard mute).
struct EqProjection {
    std::array<float, 3> gains{1, 1, 1};
    explicit EqProjection(std::array<float, 3> knobs)
    {
        for (int i = 0; i < 3; ++i)
            if (std::abs(knobs[i]) >= 0.005f)
                gains[i] = std::pow(10.f, knobs[i] * (knobs[i] < 0 ? 1.3f : 0.3f));
    }

    float apply(BandEnergy& bands) const noexcept
    {
        const auto power = [&] {
            return bands.bass * bands.bass + bands.mid * bands.mid + bands.treble * bands.treble;
        };
        const float input = power();
        if (input <= 0.f)
            return 1.f;
        bands.bass *= gains[0];
        bands.mid *= gains[1];
        bands.treble *= gains[2];
        const float ratio = std::sqrt(power() / input);
        bands.rms = std::min(1.f, bands.rms * ratio);
        return ratio;
    }
};

using Rgb8 = std::array<std::uint8_t, 3>;

// A layer has an amplitude measured against the same full-scale reference
// as the peak envelope. A negative amplitude selects the unmodified peaks.
struct VisualComponent final {
    Rgb8 color{};
    float amplitude = -1.0f;
    float opacity = 0.0f;
};

struct WaveformVisual final {
    Rgb8 geometryColor{};
    std::array<VisualComponent, 3> components{};
    std::uint8_t componentCount = 0;
};

// Stable packed color for the controller protocol. Desktop styles use a separate palette.
inline Rgb8 controllerColor(const BandEnergy& energy) noexcept
{
    const float wBass = std::pow(std::clamp(energy.bass, 0.0f, 1.0f), 2.5f);
    const float wMid = std::pow(std::clamp(energy.mid, 0.0f, 1.0f), 2.2f);
    const float wTreble = std::pow(std::clamp(energy.treble, 0.0f, 1.0f), 1.6f);
    const float sum = wBass + wMid + wTreble;
    if (sum <= 1.0e-7f)
        return {150, 170, 190};

    const float brightness = 0.58f + 0.42f
        * std::pow(std::clamp(energy.rms, 0.0f, 1.0f), 0.35f);
    const float red = ((wBass * 255.0f + wMid * 210.0f) / sum)
        * brightness;
    const float green = ((wBass * 35.0f + wMid * 255.0f
                          + wTreble * 185.0f) / sum) * brightness;
    const float blue = ((wBass * 20.0f + wTreble * 255.0f) / sum) * brightness;
    return {
        static_cast<std::uint8_t>(std::lround(std::clamp(red, 0.0f, 255.0f))),
        static_cast<std::uint8_t>(std::lround(std::clamp(green, 0.0f, 255.0f))),
        static_cast<std::uint8_t>(std::lround(std::clamp(blue, 0.0f, 255.0f)))
    };
}

// Interpolate adjacent hue anchors along the spectral axis. Non-adjacent
// bass and treble add a cool highlight instead of averaging to grey/brown.
inline Rgb8 mix(Rgb8 a, Rgb8 b, float amount) noexcept
{
    for (std::size_t channel = 0; channel < a.size(); ++channel) {
        const float low = a[channel];
        const float high = b[channel];
        a[channel] = static_cast<std::uint8_t>(
            std::sqrt(std::lerp(low * low, high * high, amount)) + 0.5f);
    }
    return a;
}

[[nodiscard]] inline WaveformVisual map(
    WaveformRenderStyle style, const BandEnergy& energy) noexcept
{
    const float bass = std::clamp(energy.bass, 0.0f, 1.0f);
    const float mid = std::clamp(energy.mid, 0.0f, 1.0f);
    const float treble = std::clamp(energy.treble, 0.0f, 1.0f);
    const float rms = std::clamp(energy.rms, 0.0f, 1.0f);
    WaveformVisual visual;

    if (style == WaveformRenderStyle::ThreeBand) {
        visual.components = {{{{81, 137, 255}, bass, 0.65f},
                              {{255, 170, 75}, mid, 0.71f},
                              {{232, 247, 255}, treble, 0.77f}}};
        visual.componentCount = 3;
        return visual;
    }

    const float strength = std::sqrt(rms);
    Rgb8 hue{151, 174, 193};
    if (style == WaveformRenderStyle::EqColor) {
        constexpr std::array<Rgb8, 3> ink{{{249, 111, 63}, {237, 214, 96}, {95, 169, 255}}};
        const std::array levels{bass, mid, treble};
        const auto dominant = std::max_element(levels.begin(), levels.end()) - levels.begin();
        if (levels[dominant] > 0.0f) {
            hue = ink[dominant];
            for (std::size_t band = 0; band < levels.size(); ++band) {
                if (band != static_cast<std::size_t>(dominant))
                    hue = mix(hue, ink[band], 0.5f * std::clamp(
                        (levels[band] / levels[dominant] - 0.65f) / 0.35f, 0.0f, 1.0f));
            }
        }
        visual.components[0] = {hue, -1.0f, 0.50f + 0.23f * strength};
        visual.componentCount = 1;
    } else {
        constexpr std::array<Rgb8, 5> spectrum{{
            {252, 43, 82}, {255, 96, 34}, {44, 236, 134},
            {27, 207, 246}, {96, 132, 255}}};
        // A soft knee keeps a strong bass hit from masking simultaneous
        // percussion. Preserve zero and keep hue independent of peak gain.
        const float reference = std::max({bass, mid, treble, 1.e-8f});
        const auto compress = [reference](float v) { return v / (1.f + 0.20f * v / reference); };
        const float warm = compress(bass);
        const float middle = compress(mid);
        const float cool = compress(treble) * 1.25f;
        const float total = warm + middle + cool;
        if (total > 0.0f) {
            // Neighbouring bands follow the palette. Simultaneous bass
            // and hats follow a separate magenta route around neutral grey.
            const float position = 2.0f * (middle + 2.0f * cool) / total;
            const auto left = std::min(3, static_cast<int>(position));
            hue = mix(spectrum[left], spectrum[left + 1], std::clamp(position - left, 0.0f, 1.0f));
            const float separated = 2.0f * std::min(warm, cool) / total;
            const float balance = cool / (warm + cool + 1.0e-8f);
            constexpr Rgb8 violet{217, 74, 255};
            const auto accent = balance < 0.5f ? mix(spectrum[0], violet, balance * 2)
                                               : mix(violet, spectrum[4], 2 * balance - 1);
            hue = mix(hue, accent, separated);
            const auto floor = *std::min_element(hue.begin(), hue.end());
            const auto ceiling = *std::max_element(hue.begin(), hue.end());
            const float cut = std::max(0.f, floor - 42.f) * 0.76f;
            for (auto& channel : hue)
                channel = static_cast<std::uint8_t>(std::lround((channel - cut) * ceiling / (ceiling - cut)));
        }
        visual.components[0] = {hue, -1.0f, 0.76f};
        visual.componentCount = 1;
    }
    visual.geometryColor = hue;
    return visual;
}

inline float foldedEnergy(float meanAmplitude, float peakAmplitude) noexcept
{
    return std::clamp(meanAmplitude * 0.68f + peakAmplitude * 0.32f,
                      0.0f, 1.0f);
}

inline float logarithmicAmplitude(float energy) noexcept
{
    return std::log1p(std::clamp(energy, 0.0f, 1.0f) * 10.0f)
        / std::log1p(10.0f);
}

// A separately measured band can extend past a short mixed-signal bin.
// Layers tied to the mixed signal are clipped by the actual peak silhouette.
template<typename Draw>
void drawLayers(const WaveformVisual& visual, double top, double bottom,
                double baseline, double scale, bool overview, bool rectified,
                float audibleGain, Draw&& draw)
{
    if (bottom <= top)
        return;
    const bool independentBands = visual.componentCount == 3;
    for (std::uint8_t i = 0; i < visual.componentCount; ++i) {
        const auto& layer = visual.components[i];
        if (layer.amplitude < 0.0f) {
            draw(layer, top, bottom);
            continue;
        }
        if (layer.amplitude == 0.0f)
            continue;
        const float energy = layer.amplitude * audibleGain;
        const double radius = scale * (overview ? logarithmicAmplitude(energy) : energy);
        const double layerTop = baseline - radius;
        const double layerBottom = rectified ? baseline : baseline + radius;
        draw(layer, independentBands ? layerTop : std::max(top, layerTop),
                    independentBands ? layerBottom : std::min(bottom, layerBottom));
    }
}

inline float verticalPixelCoverage(double top,
                                   double bottom,
                                   int physicalPixelY) noexcept
{
    if (!std::isfinite(top) || !std::isfinite(bottom) || bottom <= top)
        return 0.0f;
    const double pixelTop = static_cast<double>(physicalPixelY);
    const double covered = std::min(bottom, pixelTop + 1.0)
        - std::max(top, pixelTop);
    return static_cast<float>(std::clamp(covered, 0.0, 1.0));
}

} // namespace waveform_visual
