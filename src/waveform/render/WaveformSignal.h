#pragma once

#include "WaveformTileRasterizer.h"
#include "waveform/WaveformFilters.h"

#include <QPointF>
#include <cstring>

namespace waveform_render {

// Analytic coverage on the worker. Walk the major axis so work scales with
// segment length, not bounding box area. Max coverage joins adjacent
// segments without repeatedly adding alpha at shared sample positions.
class SignalStroke {
public:
    SignalStroke(int width, int height, double dpr)
        : w(width), h(height), radius(float(0.425 * dpr)), extent(radius + 0.5f) {}

    void moveTo(double x, double y) { last = {x, y}; }
    void moveTo(QPointF p) { last = p; }
    void lineTo(double x, double y) { lineTo(QPointF(x, y)); }
    void lineTo(QPointF p)
    {
        if (mask.empty())
            mask.resize(std::size_t(w) * h);
        const float ax = float(last.x()), ay = float(last.y());
        const float dx = float(p.x() - last.x()), dy = float(p.y() - last.y());
        last = p;
        const float length2 = dx * dx + dy * dy;
        if (!(length2 > 0))
            return;
        const float inv = 1.f / length2;
        const bool steep = std::abs(dy) > std::abs(dx);
        const float u = steep ? ay : ax, v = steep ? ax : ay;
        const float du = steep ? dy : dx, dv = steep ? dx : dy;
        const int lo = std::max(0, int(std::ceil(std::min(u, u + du) - extent - 0.5f)));
        const int hi = std::min((steep ? h : w) - 1, int(std::max(u, u + du) + extent - 0.5f));
        const float slope = dv / du;
        const float spread = extent * std::sqrt(1 + slope * slope);
        auto* data = mask.data();
        for (int i = lo; i <= hi; ++i) {
            const float a = i + 0.5f - u;
            const float middle = v + slope * a - 0.5f;
            const int start = std::max(0, int(std::ceil(middle - spread)));
            const int stop = std::min((steep ? w : h) - 1, int(middle + spread));
            for (int j = start; j <= stop; ++j) {
                const float b = j + 0.5f - v;
                const float t = std::clamp((a * du + b * dv) * inv, 0.f, 1.f);
                const float f = a - du * t, g = b - dv * t;
                const float dist2 = f * f + g * g;
                if (dist2 >= extent * extent)
                    continue;
                auto& ink = data[steep ? i * w + j : j * w + i];
                const float alpha = std::min({1.f, radius * 2, extent - std::sqrt(dist2)});
                ink = std::max(ink, static_cast<unsigned char>(255 * alpha + 0.5f));
            }
        }
    }

    void composite(QImage& image, const QImage* palette, QRgb solid, float opacity = 1.f) const
    {
        if (mask.empty())
            return;
        const auto* colors = palette ? reinterpret_cast<const QRgb*>(palette->constScanLine(0)) : nullptr;
        for (int y = 0; y < h; ++y) {
            auto* dst = reinterpret_cast<QRgb*>(image.scanLine(y));
            const auto* row = mask.data() + y * w;
            // Deep zoom strokes cover only a small fraction of a tile.
            // Skip transparent runs without touching the destination.
            constexpr unsigned char empty[16]{};
            for (int x = 0; x < w; ++x) {
                if ((x & 15) == 0 && x + 16 <= w && std::memcmp(row + x, empty, 16) == 0) {
                    x += 15;
                    continue;
                }
                if (!row[x])
                    continue;
                const auto color = colors ? colors[x] : solid;
                const int alpha = qRound(row[x] * opacity * qAlpha(color) / 255.f);
                const auto channel = [alpha](int foreground, int background) {
                    return (foreground * alpha + background * (255 - alpha) + 127) / 255;
                };
                dst[x] = qRgba(channel(qRed(color), qRed(dst[x])), channel(qGreen(color), qGreen(dst[x])),
                               channel(qBlue(color), qBlue(dst[x])), channel(255, qAlpha(dst[x])));
            }
        }
    }
private:
    int w, h;
    float radius, extent;
    QPointF last;
    std::vector<unsigned char> mask;
};

// Short windows only. No PCM copy, decoder, analysis lock or global filter
// state. Use the same signed loudest channel convention as the analyser.
inline void paintPcmWindow(QImage& image, const PcmWindow& pcm,
                           double samplesPerPixel, std::int64_t firstPixel,
                           double halfHeight, double dpr, const QImage& colors,
                           bool threeBand, std::span<const float> gains)
{
    if (pcm.channelCount < 1 || pcm.channelCount > 2 || !(samplesPerPixel > 0))
        return;
    const auto filters = waveform::filters::BandCoefficients::forSampleRate(pcm.rate);
    waveform::filters::FiltState state;
    const SignalStroke blank(image.width(), image.height(), dpr);
    std::array<SignalStroke, 3> paths{blank, blank, blank};
    SignalStroke ghost = blank;
    bool started = false;
    const double center = image.height() * 0.5;
    const int layers = threeBand ? 3 : 1;
    auto eq = pcm.equalize;
    auto sample = pcm.firstSample;
    const auto include = [](float& peak, float value) {
        if (std::abs(value) > std::abs(peak))
            peak = value;
    };
    for (std::size_t base = 0; base + pcm.channelCount <= pcm.channels.size(); base += pcm.channelCount) {
        for (std::size_t i = 0; i < pcm.channels[base].size(); ++i, ++sample) {
            const double x = static_cast<double>(sample) / samplesPerPixel - firstPixel;
            // Include the first point beyond the gutter to close the
            // segment crossing the tile boundary, even at sub-sample zoom.
            if (sample - 1 > (firstPixel + image.width() + 2) * samplesPerPixel)
                break;
            if (sample + 1 < (firstPixel - 2) * samplesPerPixel && !eq && !threeBand)
                continue;
            std::array<float, 3> values{};
            for (int c = 0; c < pcm.channelCount; ++c) {
                float v = pcm.channels[base + c][i];
                if (!std::isfinite(v))
                    v = 0;
                if (threeBand) {
                    auto& z = state.channels[c];
                    include(values[0], filters.bass.process(v, z.bass));
                    const float upper = filters.midHighPass.process(v, z.midHighPass);
                    include(values[1], filters.midLowPass.process(upper, z.midLowPass));
                    include(values[2], filters.treble.process(v, z.treble));
                } else {
                    include(values[0], eq ? eq(c, v) : v);
                }
            }
            if (x < -2.0 && sample + 1 < (firstPixel - 2) * samplesPerPixel)
                continue;
            const auto column = std::clamp(static_cast<int>(x), 0, image.width() - 1);
            const float gain = gains.empty() ? 1.f : gains[column];
            for (int layer = 0; layer < layers; ++layer) {
                auto& path = paths[layer];
                const auto y = [&](float gainValue) {
                    return center - std::clamp(values[layer] * gainValue, -1.f, 1.f) * halfHeight;
                };
                if (layer == 0 && !gains.empty()) {
                    if (gain >= 1 || !started)
                        ghost.moveTo(x, y(1));
                    else
                        ghost.lineTo(x, y(1));
                }
                if (!started || gain == 0)
                    path.moveTo(x, y(gain));
                else
                    path.lineTo(x, y(gain));
            }
            started = true;
        }
    }
    ghost.composite(image, nullptr, qRgba(111, 121, 138, 105));
    const auto bands = waveform_visual::map(waveform_visual::WaveformRenderStyle::ThreeBand, {});
    for (int layer = 0; layer < layers; ++layer) {
        const auto& ink = bands.components[layer].color;
        paths[layer].composite(image, threeBand ? nullptr : &colors, qRgba(ink[0], ink[1], ink[2], 178));
    }
}

// Interpolate premultiplied samples (source-over would brighten the overlap).
inline void blendTile(QImage& target, const QImage& other, double amount)
{
    const int weight = qRound(amount * 256);
    for (int y = 0; y < target.height(); ++y) {
        auto* dst = target.scanLine(y);
        const auto* src = other.constScanLine(y);
        for (int i = 0; i < target.width() * 4; ++i)
            dst[i] = static_cast<uchar>((dst[i] * (256 - weight) + src[i] * weight + 128) >> 8);
    }
}

// Difference array of measured amplitude intervals. Prefix summation gives
// the number of short time slices crossing each row, independent of height.
// No assumed zero crossing, RMS-shaped silhouette or synthetic texture.
class SignalDensity {
public:
    explicit SignalDensity(int height) : changes(height + 1) {}

    void add(double top, double bottom, float weight)
    {
        const int last = static_cast<int>(changes.size()) - 2;
        const int start = std::clamp(int(top), 0, last);
        const int end = std::clamp(int(bottom), start, last);
        changes[start] += weight;
        changes[end + 1] -= weight;
        first = std::min(first, start);
        stop = std::max(stop, end + 1);
        total += weight;
    }

    void composite(QImage& image, int x, const waveform_visual::Rgb8& color, float mix)
    {
        if (total <= 0)
            return;
        float coverage = 0;
        const int stride = image.bytesPerLine() / sizeof(QRgb);
        auto* dst = reinterpret_cast<QRgb*>(image.scanLine(first)) + x;
        for (int y = first; y < stop; ++y) {
            auto& pixel = dst[(y - first) * stride];
            coverage += changes[y];
            changes[y] = 0;
            if (coverage <= 0.00001f)
                continue;
            const float fraction = std::min(1.f, coverage / total);
            // Repeated visits saturate gradually. Sparse excursions keep
            // their original hue, sustained activity gets a light accent.
            const float intensity = (5.f * fraction) / (1.f + 4.f * fraction);
            const int alpha = qRound(mix * (32.f + 218.f * intensity));
            const auto ink = waveform_visual::mix(color, {255, 247, 238}, 0.34f * intensity * intensity);
            const auto channel = [alpha](int foreground, int background) {
                return (foreground * alpha + background * (255 - alpha) + 127) / 255;
            };
            pixel = qRgba(channel(ink[0], qRed(pixel)), channel(ink[1], qGreen(pixel)),
                          channel(ink[2], qBlue(pixel)), channel(255, qAlpha(pixel)));
        }
        changes[stop] = 0;
        first = std::numeric_limits<int>::max();
        stop = 0;
        total = 0;
    }
private:
    std::vector<float> changes;
    int first = std::numeric_limits<int>::max(), stop = 0;
    float total = 0;
};
} // namespace waveform_render
