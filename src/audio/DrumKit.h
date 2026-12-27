#pragma once

// Built-in drum synthesizer. It renders eight one-shot drum sounds into plain PCM so they can be installed
// as sampler pads: they are then playable, sequenced and pitched like any other sample.
// Pure standard C++ (no JUCE/Qt), deterministic, and cheap enough to render on demand.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace brockdj::drums {

inline constexpr int kPads = 8;
inline constexpr int kKits = 2;

struct PadInfo {
    const char* name;
    const char* color;
    double gain;
};

// The pad order is the same in every kit.
inline constexpr PadInfo kPadInfo[kPads] = {
    {"Kick",        "#e8553d", 1.00}, {"Snare",      "#f2b134", 0.95}, {"Clap",       "#ff7ab8", 0.90},
    {"Closed Hat",  "#56a8ff", 0.75}, {"Open Hat",   "#7cc4ff", 0.75}, {"Tom",        "#b48cff", 0.95},
    {"Rim",         "#43d17b", 0.85}, {"Perc",       "#e0a344", 0.85},
};
inline constexpr const char* kKitNames[kKits] = {"808", "909"};

namespace detail {
inline constexpr double kPi = 3.14159265358979323846;
struct Noise {
    std::uint32_t state;
    explicit Noise(std::uint32_t seed) : state(seed ? seed : 1u) {}
    float next() {
        state ^= state << 13; state ^= state >> 17; state ^= state << 5;
        return static_cast<float>(state) / 2147483648.0f - 1.0f;
    }
};
// One-pole high-pass and low-pass.
struct HighPass {
    float a, x1 = 0, y1 = 0;
    HighPass(double cutoff, double rate) : a(static_cast<float>(std::exp(-2.0 * kPi * cutoff / rate))) {}
    float process(float x) { const float y = a * (y1 + x - x1); x1 = x; y1 = y; return y; }
};
struct LowPass {
    float a, y1 = 0;
    LowPass(double cutoff, double rate) : a(static_cast<float>(1.0 - std::exp(-2.0 * kPi * cutoff / rate))) {}
    float process(float x) { y1 += a * (x - y1); return y1; }
};
inline void finish(std::vector<float>& out, double rate) {
    float peak = 0;
    for (auto& v : out) { if (!std::isfinite(v)) v = 0; peak = std::max(peak, std::abs(v)); }
    const float scale = peak > 1e-6f ? 0.9f / peak : 1.0f;
    const int fade = std::max(1, static_cast<int>(rate * 0.006));
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] *= scale;
        const auto left = static_cast<int>(out.size() - i);
        if (left < fade) out[i] *= static_cast<float>(left) / fade;
    }
}
}  // namespace detail

// Renders one drum voice as mono PCM. `kit`: 0 = 808 (long, round), 1 = 909 (short, punchy).
inline std::vector<float> render(int kit, int pad, double rate = 44100.0) {
    using namespace detail;
    kit = std::clamp(kit, 0, kKits - 1);
    pad = std::clamp(pad, 0, kPads - 1);
    const bool punch = kit == 1;
    const double seconds[kPads] = {punch ? 0.5 : 0.8, 0.35, 0.4, 0.16, 0.8, 0.55, 0.14, 0.5};
    std::vector<float> out(static_cast<std::size_t>(seconds[pad] * rate), 0.0f);
    Noise noise(0x1234567u + static_cast<std::uint32_t>(pad) * 7919u + static_cast<std::uint32_t>(kit) * 104729u);
    double phase = 0, phase2 = 0;
    HighPass snareHigh(1500, rate), clapHigh(900, rate), hatHigh(punch ? 7500 : 6500, rate), hatHigh2(7000, rate);
    LowPass clapLow(3800, rate), percLow(5200, rate);
    const double squares[6] = {205.3, 304.4, 369.6, 522.7, 540.0, 800.0};
    double squarePhase[6] = {};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        double v = 0;
        switch (pad) {
        case 0: {   // kick: pitch drop, with a short click and (909) a little drive
            const double freq = punch ? 52 + 190 * std::exp(-t / 0.018) : 42 + 130 * std::exp(-t / 0.035);
            phase += 2 * kPi * freq / rate;
            const double amp = std::exp(-t / (punch ? 0.15 : 0.30)) * (1 - std::exp(-t / 0.0006));
            v = std::sin(phase) * amp + noise.next() * 0.25 * std::exp(-t / 0.002);
            if (punch) v = std::tanh(v * 2.4);
            break;
        }
        case 1: {   // snare: two tones plus filtered noise
            const double tone = std::sin(2 * kPi * 185 * t) * std::exp(-t / 0.08) * 0.6 + std::sin(2 * kPi * 330 * t) * std::exp(-t / 0.05) * 0.3;
            const double hiss = snareHigh.process(noise.next()) * std::exp(-t / (punch ? 0.10 : 0.15)) * 0.9;
            v = tone + hiss;
            break;
        }
        case 2: {   // clap: a few quick noise bursts and a tail
            double env = std::exp(-t / 0.11) * 0.6;
            for (const double start : {0.0, 0.011, 0.022, 0.034}) {
                const double d = t - start;
                if (d >= 0 && d < 0.02) env = std::max(env, std::exp(-d / 0.004));
            }
            v = clapLow.process(clapHigh.process(noise.next())) * env;
            break;
        }
        case 3:
        case 4: {   // hats: six detuned square waves through a high-pass
            double sum = 0;
            for (int k = 0; k < 6; ++k) {
                squarePhase[k] += squares[k] * (punch ? 1.12 : 1.0) / rate;
                squarePhase[k] -= std::floor(squarePhase[k]);
                sum += squarePhase[k] < 0.5 ? 1.0 : -1.0;
            }
            const double tau = pad == 3 ? 0.028 : 0.22;
            v = hatHigh2.process(hatHigh.process(static_cast<float>(sum / 6.0 + noise.next() * 0.25))) * std::exp(-t / tau);
            break;
        }
        case 5: {   // tom
            const double freq = (punch ? 115 : 100) + 70 * std::exp(-t / 0.05);
            phase += 2 * kPi * freq / rate;
            v = std::sin(phase) * std::exp(-t / 0.20) + noise.next() * 0.1 * std::exp(-t / 0.004);
            break;
        }
        case 6: {   // rim shot
            v = (std::sin(2 * kPi * 820 * t) + 0.6 * std::sin(2 * kPi * 1710 * t)) * std::exp(-t / 0.012)
                + noise.next() * 0.35 * std::exp(-t / 0.003);
            break;
        }
        case 7: {   // cowbell-like percussion
            phase += 2 * kPi * 540 / rate; phase2 += 2 * kPi * 800 / rate;
            const double square = (std::sin(phase) > 0 ? 1.0 : -1.0) + (std::sin(phase2) > 0 ? 1.0 : -1.0);
            v = percLow.process(static_cast<float>(square)) * std::exp(-t / 0.13) * 0.5;
            break;
        }
        default: break;
        }
        out[i] = static_cast<float>(v);
    }
    detail::finish(out, rate);
    return out;
}

// 16-bit stereo PCM WAV. Returns false when the file cannot be written.
inline bool writeWav(const std::string& path, const std::vector<float>& mono, int rate = 44100) {
    std::ofstream file(path, std::ios::binary);
    if (!file) return false;
    const auto put32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) file.put(static_cast<char>((v >> (8 * i)) & 255)); };
    const auto put16 = [&](std::uint16_t v) { for (int i = 0; i < 2; ++i) file.put(static_cast<char>((v >> (8 * i)) & 255)); };
    const auto dataBytes = static_cast<std::uint32_t>(mono.size() * 4);
    file.write("RIFF", 4); put32(36 + dataBytes); file.write("WAVEfmt ", 8);
    put32(16); put16(1); put16(2); put32(static_cast<std::uint32_t>(rate)); put32(static_cast<std::uint32_t>(rate) * 4); put16(4); put16(16);
    file.write("data", 4); put32(dataBytes);
    for (const float v : mono) {
        const auto s = static_cast<std::int16_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * 32767.0f));
        put16(static_cast<std::uint16_t>(s)); put16(static_cast<std::uint16_t>(s));
    }
    return static_cast<bool>(file);
}

}  // namespace brockdj::drums
