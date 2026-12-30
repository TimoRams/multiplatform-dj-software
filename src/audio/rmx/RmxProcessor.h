#pragma once

// Audio of the RMX-style remix station. It sits on the master mix:
//
//   input -> [FX SOURCE: input, x-pad] -> ISOLATE -> SCENE -> (release effect) -> output level
//
// Everything is allocated in prepare(); process() takes no locks and allocates nothing. The control thread
// writes the state with setState(), the tempo with setClock() and drum hits with hit(). Pure standard C++.
// Values marked [V] in docs/rmx.md are proposals and may be tuned.

#include "audio/DrumKit.h"
#include "audio/rmx/RmxTypes.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace brockdj::rmx {

namespace dsp {

inline constexpr float kPi = 3.14159265358979f;

// Zero-delay state-variable filter (second order).
struct Svf {
    float ic1 = 0, ic2 = 0, g = 0, k = 1.41421356f, a1 = 0, a2 = 0, a3 = 0;
    struct Out { float lp, bp, hp; };
    void set(float cutoff, float rate, float q = 0.70710678f) noexcept
    {
        cutoff = std::clamp(cutoff, 10.0f, rate * 0.45f);
        g = std::tan(kPi * cutoff / rate);
        k = 1.0f / std::max(0.1f, q);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
    Out tick(float x) noexcept
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2 * v1 - ic1;
        ic2 = 2 * v2 - ic2;
        return {v2, v1, x - k * v1 - v2};
    }
    void reset() noexcept { ic1 = ic2 = 0; }
};

// Fourth-order Linkwitz-Riley: two Butterworth sections in a row.
struct Lr4 {
    Svf a, b, c, d;   // a,b low-pass chain; c,d high-pass chain
    void set(float cutoff, float rate) noexcept { a.set(cutoff, rate); b.set(cutoff, rate); c.set(cutoff, rate); d.set(cutoff, rate); }
    float low(float x) noexcept { return b.tick(a.tick(x).lp).lp; }
    float high(float x) noexcept { return d.tick(c.tick(x).hp).hp; }
    void reset() noexcept { a.reset(); b.reset(); c.reset(); d.reset(); }
};

inline float slew(float current, float target, float coefficient) noexcept { return current + (target - current) * coefficient; }
inline float coefficientFor(double seconds, double rate) noexcept { return 1.0f - std::exp(-1.0f / std::max(1.0f, static_cast<float>(seconds * rate))); }
inline float wrap01(float x) noexcept { return x - std::floor(x); }

struct Noise {
    std::uint32_t s = 2463534242u;
    float next() noexcept { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return static_cast<float>(s) / 2147483648.0f - 1.0f; }
};

// Delay line of one channel with linear interpolation.
struct Line {
    std::vector<float> buffer;
    std::size_t write = 0;
    void allocate(std::size_t frames) { buffer.assign(std::max<std::size_t>(frames, 16), 0.0f); write = 0; }
    void push(float x) noexcept { buffer[write] = x; if (++write >= buffer.size()) write = 0; }
    float read(float delaySamples) const noexcept
    {
        const float size = static_cast<float>(buffer.size());
        delaySamples = std::clamp(delaySamples, 1.0f, size - 2.0f);
        float position = static_cast<float>(write) - delaySamples;
        if (position < 0) position += size;
        const std::size_t i0 = static_cast<std::size_t>(position);
        const float frac = position - static_cast<float>(i0);
        const std::size_t i1 = i0 + 1 >= buffer.size() ? 0 : i0 + 1;
        return buffer[i0] + (buffer[i1] - buffer[i0]) * frac;
    }
    void clear() noexcept { std::fill(buffer.begin(), buffer.end(), 0.0f); }
};

// Pitch shifter made of two crossfading read heads on a short delay line. It sits inside the feedback loop
// of the spiral: every repeat is shifted once more.
struct Shifter {
    Line line;
    float phase = 0;
    float window = 2400;
    void allocate(float windowSamples) { window = windowSamples; line.allocate(static_cast<std::size_t>(windowSamples) + 8); phase = 0; }
    float tick(float x, float ratio) noexcept
    {
        line.push(x);
        phase += (1.0f - ratio) / window;
        phase -= std::floor(phase);
        const float p2 = wrap01(phase + 0.5f);
        const float w1 = std::sin(kPi * phase), w2 = std::sin(kPi * p2);
        return line.read(phase * window + 2.0f) * w1 * w1 + line.read(p2 * window + 2.0f) * w2 * w2;
    }
};

// Stereo echo with a filter and optional pitch shift in the loop. The delay time changes with a crossfade
// between two read heads, so a turn of the knob never clicks.
struct Echo {
    Line left, right;
    Svf loopFilter[2];
    Shifter shifter[2];
    float timeA = 4800, timeB = 4800, mixB = 0;   // mixB: 0 = head A, 1 = head B
    bool toB = false;
    float step = 0.001f;
    float target = 4800;
    float rate = 48000;
    void prepare(double sampleRate, float maxSeconds)
    {
        rate = static_cast<float>(sampleRate);
        left.allocate(static_cast<std::size_t>(rate * maxSeconds));
        right.allocate(static_cast<std::size_t>(rate * maxSeconds));
        shifter[0].allocate(rate * 0.05f);
        shifter[1].allocate(rate * 0.05f);
        step = 1.0f / (rate * 0.03f);
        timeA = timeB = target = rate * 0.25f;
    }
    void setTime(float samples) noexcept
    {
        samples = std::clamp(samples, 32.0f, static_cast<float>(left.buffer.size()) - 8.0f);
        if (std::abs(samples - target) < 1.5f) return;
        target = samples;
        if (toB) { timeA = samples; toB = false; } else { timeB = samples; toB = true; }
    }
    // filterType: 0 none, 1 low-pass, 2 high-pass, 3 band-pass. pitchRatio 1 = no shift.
    void tick(float inL, float inR, float feedback, int filterType, float pitchRatio, float& outL, float& outR) noexcept
    {
        mixB = std::clamp(mixB + (toB ? step : -step), 0.0f, 1.0f);
        const float tapL = left.read(timeA) * (1 - mixB) + left.read(timeB) * mixB;
        const float tapR = right.read(timeA) * (1 - mixB) + right.read(timeB) * mixB;
        outL = tapL;
        outR = tapR;
        float l = tapL, r = tapR;
        if (pitchRatio != 1.0f) { l = shifter[0].tick(l, pitchRatio); r = shifter[1].tick(r, pitchRatio); }
        if (filterType != 0) {
            const auto fl = loopFilter[0].tick(l), fr = loopFilter[1].tick(r);
            l = filterType == 1 ? fl.lp : filterType == 2 ? fl.hp : fl.bp * 1.6f;
            r = filterType == 1 ? fr.lp : filterType == 2 ? fr.hp : fr.bp * 1.6f;
        }
        left.push(inL + std::tanh(l * feedback));
        right.push(inR + std::tanh(r * feedback));
    }
};

// Small Schroeder reverb (four combs and two all-passes per side).
struct Reverb {
    struct Comb { Line line; float store = 0; int length = 1; };
    struct Allpass { Line line; int length = 1; };
    std::array<Comb, 4> combs[2];
    std::array<Allpass, 2> allpasses[2];
    void prepare(double rate)
    {
        static constexpr int kComb[4] = {1116, 1188, 1277, 1356};
        static constexpr int kAll[2] = {556, 441};
        const double scale = rate / 44100.0;
        for (int ch = 0; ch < 2; ++ch) {
            for (int i = 0; i < 4; ++i) {
                combs[ch][i].length = static_cast<int>(kComb[i] * scale) + ch * 23;
                combs[ch][i].line.allocate(static_cast<std::size_t>(combs[ch][i].length) + 4);
                combs[ch][i].store = 0;
            }
            for (int i = 0; i < 2; ++i) {
                allpasses[ch][i].length = static_cast<int>(kAll[i] * scale) + ch * 11;
                allpasses[ch][i].line.allocate(static_cast<std::size_t>(allpasses[ch][i].length) + 4);
            }
        }
    }
    // size 0..1 sets the decay; damping is fixed
    float tick(int ch, float x, float size) noexcept
    {
        const float feedback = 0.70f + 0.26f * size, damp = 0.35f;
        float sum = 0;
        for (auto& c : combs[ch]) {
            const float y = c.line.read(static_cast<float>(c.length));
            c.store = y * (1 - damp) + c.store * damp;
            c.line.push(x * 0.15f + c.store * feedback);
            sum += y;
        }
        for (auto& a : allpasses[ch]) {
            const float buffered = a.line.read(static_cast<float>(a.length));
            a.line.push(sum + buffered * 0.5f);
            sum = buffered - sum;
        }
        return sum;
    }
};

} // namespace dsp

class RmxProcessor final {
public:
    static constexpr int kDrums = 4;                 // kick, snare, clap, hi-hat
    static constexpr int kMaxEvents = 128;

    void prepare(double sampleRate, int maximumBlock)
    {
        m_rate = std::max(8000.0, sampleRate);
        m_block = std::max(16, maximumBlock);
        const auto rate = static_cast<float>(m_rate);
        for (int b = 0; b < 3; ++b) {
            m_band[b] = {};
            for (int ch = 0; ch < 2; ++ch) {
                m_band[b].delay[ch].allocate(static_cast<std::size_t>(rate * 1.2f));
                m_band[b].ring[ch].allocate(static_cast<std::size_t>(rate * 4.5f));
            }
        }
        for (int ch = 0; ch < 2; ++ch) {
            m_split1[ch].set(250.0f, rate); m_split2[ch].set(2500.0f, rate);
            m_comp[ch].set(2500.0f, rate);
            m_split1[ch].reset(); m_split2[ch].reset(); m_comp[ch].reset();
        }
        m_scene.prepare(m_rate);
        m_release.prepare(m_rate);
        m_inRing[0].assign(static_cast<std::size_t>(rate * 8.0f), 0.0f);
        m_inRing[1].assign(static_cast<std::size_t>(rate * 8.0f), 0.0f);
        m_inWrite = 0;
        for (int d = 0; d < kDrums; ++d) m_drum[d] = drums::render(0, d, m_rate);
        m_voices = {};
        m_state = {};
        m_ready = true;
    }

    // Control thread.
    void setState(const RmxState& state) noexcept
    {
        m_seq.fetch_add(1, std::memory_order_acq_rel);
        std::memcpy(static_cast<void*>(&m_shared), &state, sizeof(RmxState));
        m_seq.fetch_add(1, std::memory_order_release);
    }
    // beatInBar: the position inside the bar of the master deck, 0..4.
    void setClock(double bpm, double beatInBar) noexcept
    {
        m_bpmShared.store(static_cast<float>(bpm), std::memory_order_relaxed);
        m_phaseShared.store(static_cast<float>(beatInBar), std::memory_order_relaxed);
        m_clockSeq.fetch_add(1, std::memory_order_release);
    }
    // Tempo without a phase: the station runs on its own beat counter (no deck playing, or a typed tempo).
    void setTempo(double bpm) noexcept { m_bpmShared.store(static_cast<float>(bpm), std::memory_order_relaxed); }
    // A single hit of KICK..HI HAT (always immediate, quantize or not).
    void hit(PadSource source) noexcept
    {
        const int index = static_cast<int>(source) - 1;
        if (index >= 0 && index < kDrums) m_hits[index].fetch_add(1, std::memory_order_release);
    }
    void clearOverdub(PadSource source) noexcept
    {
        const int index = static_cast<int>(source) - 1;
        if (index >= 0 && index < kDrums) m_deleteMask.fetch_or(1 << index, std::memory_order_release);
    }
    // HOLD + drum while OVERDUB runs: switches one sound of the loop mute / audible.
    void toggleOverdubMute(PadSource source) noexcept
    {
        const int index = static_cast<int>(source) - 1;
        if (index >= 0 && index < kDrums) m_muteMask.fetch_xor(1 << index, std::memory_order_release);
    }
    // Which decks go through the station (bit 0 = deck A ...). The others bypass it.
    // Off by default: then no deck goes through it and it makes no sound at all.
    void setEnabled(bool on) noexcept { m_enabled.store(on, std::memory_order_relaxed); }
    [[nodiscard]] bool enabled() const noexcept { return m_enabled.load(std::memory_order_relaxed); }
    void setDeckMask(int mask) noexcept { m_deckMask.store(mask & 0xF, std::memory_order_relaxed); }
    [[nodiscard]] int deckMask() const noexcept { return m_deckMask.load(std::memory_order_relaxed); }
    // How many strip repeats were struck since the start (for tests and meters).
    [[nodiscard]] unsigned repeatHits() const noexcept { return m_repeatCount.load(std::memory_order_relaxed); }
    [[nodiscard]] float outputPeak() const noexcept { return m_peak.load(std::memory_order_relaxed); }
    [[nodiscard]] bool releaseActive() const noexcept { return m_releaseActive.load(std::memory_order_relaxed); }

    void process(float* left, float* right, int samples) noexcept
    {
        if (!m_ready || samples <= 0) return;
        RmxState s;
        for (int attempt = 0; attempt < 4; ++attempt) {
            const auto before = m_seq.load(std::memory_order_acquire);
            if (before & 1u) continue;
            std::memcpy(static_cast<void*>(&s), &m_shared, sizeof(RmxState));
            if (m_seq.load(std::memory_order_acquire) == before) break;
        }
        syncClock();
        const Hits hitNow = consumeHits();
        const bool anyHit = hitNow[0] || hitNow[1] || hitNow[2] || hitNow[3];
        const bool idle = !anyHit && s.scene == SceneFx::None && s.isolate == IsolateFx::None && s.lever < 0.02f
            && !m_scene.ringing() && !m_release.active() && m_state.scene == SceneFx::None
            && !(s.padTouched || s.padHold) && m_padMode == PadMode::Idle && !hasVoices()
            && !m_scene.pending(s.scene) && s.outputLevel == 1.0f && s.overdub != Overdub::Running;
        if (idle) {
            // Nothing is running: keep the rings filled so a release or a roll has material, change nothing else.
            float idlePeak = 0;
            for (int i = 0; i < samples; ++i) {
                recordInput(left[i], right[i]); m_release.record(left[i], right[i]); m_beat += m_beatPerSample;
                idlePeak = std::max(idlePeak, std::max(std::abs(left[i]), std::abs(right[i])));
            }
            publishPeak(idlePeak, samples);   // the meter shows what passes through, also with the knob at its default
            m_state = s;
            m_releaseActive.store(false, std::memory_order_relaxed);
            return;
        }
        const float smoothParam = dsp::coefficientFor(0.015, m_rate);
        const float smoothLevel = dsp::coefficientFor(0.020, m_rate);
        float peak = 0;
        if ((m_deleteMask.load(std::memory_order_acquire)) != 0) {
            const int mask = m_deleteMask.exchange(0, std::memory_order_acq_rel);
            for (int e = 0; e < m_eventCount; ++e)
                if (mask & (1 << m_events[e].drum)) m_events[e].drum = -1;
        }
        if (s.overdub == Overdub::Off && m_state.overdub != Overdub::Off) m_eventCount = 0;
        // One-shot drum hits take effect at the start of the block.
        for (int d = 0; d < kDrums; ++d)
            if (hitNow[d]) {
                triggerDrum(d, s.padLevel, s.padPitch);
                if (s.overdub == Overdub::Running && m_eventCount < kMaxEvents)
                    m_events[m_eventCount++] = {static_cast<float>(std::fmod(m_beat, 4.0)), d, s.padPitch};
            }
        updatePadMode(s);
        const IsolateFx isolate = s.isolate;
        for (int i = 0; i < samples; ++i) {
            m_level = dsp::slew(m_level, s.padLevel, smoothLevel);
            m_pitch = dsp::slew(m_pitch, s.padPitch, smoothLevel);
            m_outLevel = dsp::slew(m_outLevel, s.outputLevel, smoothLevel);
            m_k[0] = dsp::slew(m_k[0], s.low, smoothParam);
            m_k[1] = dsp::slew(m_k[1], s.mid, smoothParam);
            m_k[2] = dsp::slew(m_k[2], s.hi, smoothParam);
            const float inL = left[i], inR = right[i];
            recordInput(inL, inR);
            const double beat = m_beat;
            runOverdub(s, beat);
            float padL = 0, padR = 0;
            runDrumRepeat(s, beat);
            renderVoices(padL, padR);
            float loopL = 0, loopR = 0;
            const float trackGain = runRoll(s, beat, loopL, loopR);
            padL += loopL * m_level * 1.4f; padR += loopR * m_level * 1.4f;
            const float tl = inL * trackGain, tr = inR * trackGain;
            // FX SOURCE
            float srcL = (s.sourceInput ? tl : 0.0f) + (s.sourcePad ? padL : 0.0f);
            float srcR = (s.sourceInput ? tr : 0.0f) + (s.sourcePad ? padR : 0.0f);
            const float bypassL = (s.sourceInput ? 0.0f : tl) + (s.sourcePad ? 0.0f : padL);
            const float bypassR = (s.sourceInput ? 0.0f : tr) + (s.sourcePad ? 0.0f : padR);
            runIsolate(isolate, beat, srcL, srcR);
            float outL = srcL, outR = srcR;
            m_scene.tick(s, m_bpm, outL, outR);
            m_release.tick(s, m_bpm, outL, outR);
            outL = (outL + bypassL) * m_outLevel;
            outR = (outR + bypassR) * m_outLevel;
            if (!std::isfinite(outL) || !std::isfinite(outR)) { outL = outR = 0; resetFilters(); }
            left[i] = outL; right[i] = outR;
            peak = std::max(peak, std::max(std::abs(outL), std::abs(outR)));
            m_beat += m_beatPerSample;
        }
        publishPeak(peak, samples);
        m_releaseActive.store(m_release.active(), std::memory_order_relaxed);
        m_state = s;
    }

private:
    using Hits = std::array<bool, kDrums>;

    struct Band {
        dsp::Line delay[2], ring[2];
        float env = 0, gate = 1, transGate = 1;
        bool open = true;
        bool rolling = false;
        std::size_t rollStart = 0, rollPos = 0, rollLen = 1, liveLeft = 0, recorded = 0;
        int rollIndex = -1;
    };
    struct Voice {
        const std::vector<float>* data = nullptr;
        double pos = 0, ratio = 1;
        float gain = 0, fade = 1;
        bool active = false, stolen = false;
    };
    struct Event { float beat; int drum; float pitch; };
    enum class PadMode { Idle, Drum, RollPending, RollLive, RollLoop, RollFade };

    // ---- scene effects --------------------------------------------------------------------------
    struct SceneUnit {
        dsp::Echo echo;
        dsp::Reverb reverb;
        dsp::Svf filter[2], noiseFilter, revFilter[2];
        dsp::Noise noise;
        SceneFx fx = SceneFx::None;
        float amount = 0, sub1 = 0.5f, sub2 = 0.5f, inGain = 0, tailTimer = 0;
        float crushHold[2] = {0, 0};
        int crushCount = 0;
        float lfo = 0;
        double rate = 48000;
        float cAmount = 0.001f, cSub = 0.001f, cGain = 0.001f;
        void prepare(double sampleRate)
        {
            rate = sampleRate;
            echo.prepare(sampleRate, 9.0f);
            reverb.prepare(sampleRate);
            cAmount = dsp::coefficientFor(0.015, rate);
            cSub = dsp::coefficientFor(0.03, rate);
            cGain = dsp::coefficientFor(0.010, rate);
            amount = 0; inGain = 0; fx = SceneFx::None;
        }
        [[nodiscard]] bool ringing() const noexcept { return tailTimer > 0; }
        [[nodiscard]] bool pending(SceneFx next) const noexcept { return next != fx; }
        static float echoBeats(float sub1) noexcept
        {
            static constexpr float kRange[4] = {0.125f, 0.25f, 0.5f, 0.75f};   // [V]
            return kRange[std::clamp(static_cast<int>(sub1 * 4.0f), 0, 3)];
        }
        void tick(const RmxState& s, double bpm, float& l, float& r) noexcept
        {
            const bool on = s.scene != SceneFx::None;
            if (on) {
                if (s.scene != fx) { fx = s.scene; for (auto& f : filter) f.reset(); noiseFilter.reset(); }
                tailTimer = static_cast<float>(rate * 4.0);
            } else if (tailTimer > 0) {
                tailTimer -= 1.0f;
            }
            if (fx == SceneFx::None) return;
            inGain = dsp::slew(inGain, on ? 1.0f : 0.0f, cGain);
            amount = dsp::slew(amount, on ? s.sceneAmount : amount, cAmount);
            sub1 = dsp::slew(sub1, s.sub1, cSub);
            sub2 = dsp::slew(sub2, s.sub2, cSub);
            if (!on && tailTimer <= 0) { fx = SceneFx::None; echo.left.clear(); echo.right.clear(); return; }
            const float rateF = static_cast<float>(rate);
            const double beatSeconds = 60.0 / std::max(40.0, bpm > 0 ? bpm : 120.0);
            const float a = amount;
            const float xl = l * inGain, xr = r * inGain;
            const float wetGate = std::min(1.0f, a * 10.0f);
            const float dryHold = 1.0f - inGain;
            float outL = l, outR = r;
            lfo += 0.4f / rateF; lfo -= std::floor(lfo);
            const float lfoValue = std::sin(2.0f * dsp::kPi * lfo);
            const float depth = std::abs(sub2 - 0.5f) * 2.0f;
            float eL = 0, eR = 0;
            const float echoSamples = static_cast<float>(echoBeats(sub1) * beatSeconds * rate);
            switch (fx) {
            case SceneFx::BpfEcho: {
                const float cutoff = 150.0f * std::pow(50.0f, a) * std::pow(2.0f, depth * lfoValue);
                filter[0].set(cutoff, rateF, 2.0f); filter[1].set(cutoff, rateF, 2.0f);
                const float bl = filter[0].tick(xl).bp, br = filter[1].tick(xr).bp;
                echo.setTime(echoSamples); echo.tick(bl, br, 0.55f, 0, 1.0f, eL, eR);
                outL = l + (bl + eL) * wetGate * 1.2f; outR = r + (br + eR) * wetGate * 1.2f;
                break; }
            case SceneFx::Echo: {
                const float cutoff = 400.0f * std::pow(40.0f, sub2);   // sub 2: filter in the loop
                echo.loopFilter[0].set(cutoff, rateF, 0.7f); echo.loopFilter[1].set(cutoff, rateF, 0.7f);
                echo.setTime(echoSamples); echo.tick(xl, xr, 0.6f, sub2 < 0.98f ? 1 : 0, 1.0f, eL, eR);
                outL = l * (1.0f - 0.5f * a * inGain) + eL * (a * 1.1f * std::min(1.0f, a * 10.0f));
                outR = r * (1.0f - 0.5f * a * inGain) + eR * (a * 1.1f * std::min(1.0f, a * 10.0f));
                break; }
            case SceneFx::Noise: {
                const float cutoff = 100.0f * std::pow(100.0f, a) * std::pow(2.0f, depth * lfoValue);
                noiseFilter.set(cutoff, rateF, 1.2f);
                const float level = sub1 * sub1 * 1.5f;
                const float n = noiseFilter.tick(noise.next()).bp * level * inGain;
                echo.setTime(echoSamples); echo.tick(n, n, 0.5f, 0, 1.0f, eL, eR);
                const float gate = std::min(1.0f, a * 12.0f);
                outL = l + (n * 2.0f + eL) * gate * 0.5f; outR = r + (n * 2.0f + eR) * gate * 0.5f;
                break; }
            case SceneFx::SpiralUp:
            case SceneFx::SpiralDown: {
                const float beats = 0.0625f + 0.45f * a;
                const float semis = 1.0f + sub2 * 6.0f;
                const float ratio = std::pow(2.0f, (fx == SceneFx::SpiralUp ? semis : -semis) / 12.0f);
                echo.setTime(static_cast<float>(beats * beatSeconds * rate));
                echo.tick(xl, xr, 0.35f + 0.45f * sub1, 0, ratio, eL, eR);
                const float wet = std::min(1.0f, a * 10.0f) * 0.8f;
                outL = l + eL * wet; outR = r + eR * wet;
                break; }
            case SceneFx::ReverbUp:
            case SceneFx::ReverbDown: {
                const bool up = fx == SceneFx::ReverbUp;
                const float cutoff = up ? 20.0f * std::pow(150.0f, sub2) : 20000.0f * std::pow(0.025f, sub2);
                revFilter[0].set(cutoff, rateF); revFilter[1].set(cutoff, rateF);
                float wl = reverb.tick(0, xl, sub1), wr = reverb.tick(1, xr, sub1);
                const auto fl = revFilter[0].tick(wl), fr = revFilter[1].tick(wr);
                wl = up ? fl.hp : fl.lp; wr = up ? fr.hp : fr.lp;
                outL = l * (1.0f - 0.3f * a * inGain) + wl * a * 2.2f; outR = r * (1.0f - 0.3f * a * inGain) + wr * a * 2.2f;
                break; }
            case SceneFx::HpfEcho:
            case SceneFx::LpfEcho: {
                const bool high = fx == SceneFx::HpfEcho;
                const float cutoff = (high ? 8.0f * std::pow(1000.0f, a) : 20000.0f * std::pow(0.005f, a)) * std::pow(2.0f, depth * 0.7f * lfoValue);
                filter[0].set(cutoff, rateF); filter[1].set(cutoff, rateF);
                const auto fl = filter[0].tick(xl), fr = filter[1].tick(xr);
                const float fL = high ? fl.hp : fl.lp, fR = high ? fr.hp : fr.lp;
                echo.setTime(echoSamples); echo.tick(fL, fR, 0.55f, 0, 1.0f, eL, eR);
                const float gate = std::min(1.0f, a * 10.0f);
                outL = fL + eL * 0.7f * gate + l * dryHold; outR = fR + eR * 0.7f * gate + r * dryHold;
                break; }
            case SceneFx::CrushEcho: {
                const float bits = 16.0f - a * 13.0f;
                const float steps = std::exp2(bits - 1.0f);
                const int hold = 1 + static_cast<int>(a * 20.0f);
                if (crushCount <= 0) { crushHold[0] = std::round(xl * steps) / steps; crushHold[1] = std::round(xr * steps) / steps; crushCount = hold; }
                --crushCount;
                echo.setTime(echoSamples); echo.tick(crushHold[0], crushHold[1], 0.5f, 0, 1.0f, eL, eR);
                const float amountMix = std::min(1.0f, a * 6.0f);
                outL = l * (1.0f - amountMix * inGain) + crushHold[0] * amountMix + eL * a * 0.5f;
                outR = r * (1.0f - amountMix * inGain) + crushHold[1] * amountMix + eR * a * 0.5f;
                break; }
            default: break;
            }
            l = outL; r = outR;
        }
    };

    // ---- release effects ------------------------------------------------------------------------
    struct ReleaseUnit {
        std::vector<float> ring[2];
        std::size_t write = 0, filled = 0;
        double spinScale = 1.0;
        dsp::Echo echo;
        bool engaged = false;
        double behind = 0, elapsed = 0, duration = 1, rate = 1, startRate = 1;
        float mix = 0, gain = 1, feed = 0;
        ReleaseFx type = ReleaseFx::Echo;
        double sampleRate = 48000;
        float cMix = 0.001f;
        void prepare(double r)
        {
            sampleRate = r;
            for (auto& v : ring) v.assign(static_cast<std::size_t>(r * 32.0), 0.0f);
            write = 0;
            echo.prepare(r, 3.0f);
            cMix = dsp::coefficientFor(0.015, r);
            engaged = false; mix = 0;
        }
        [[nodiscard]] bool active() const noexcept { return engaged || mix > 0.001f; }
        // While nothing runs the buffer keeps listening, so a lever pull has material to work on.
        void record(float l, float r) noexcept
        {
            ring[0][write] = l; ring[1][write] = r;
            if (++write >= ring[0].size()) write = 0;
            if (filled < ring[0].size()) ++filled;
        }
        static double beatsFor(ReleaseFx type, int stage) noexcept
        {
            static constexpr double kBrake[3] = {4, 2, 1}, kSpin[3] = {4, 2, 1}, kEcho[3] = {0.5, 0.25, 0.125};   // [V]
            return type == ReleaseFx::VinylBrake ? kBrake[stage] : type == ReleaseFx::BackSpin ? kSpin[stage] : kEcho[stage];
        }
        void tick(const RmxState& s, double bpm, float& l, float& r) noexcept
        {
            const std::size_t size = ring[0].size();
            ring[0][write] = l; ring[1][write] = r;
            const bool pulled = s.lever > 0.05f;
            const double beatSeconds = 60.0 / std::max(40.0, bpm > 0 ? bpm : 120.0);
            const int stage = leverStage(s.lever);
            if (pulled && !engaged) {            // lever pulled: freeze what is in the buffer
                engaged = true; behind = 0; elapsed = 0; type = s.release; feed = 1.0f; gain = 1.0f;
                startRate = 1.0;
                duration = std::max(0.02, beatsFor(type, stage) * beatSeconds * sampleRate);
                echo.left.clear(); echo.right.clear();
                // A spin of N beats reads about 3N beats back: with less material in the buffer it starts slower.
                spinScale = std::min(1.0, std::max(0.05, (static_cast<double>(filled) - 64.0) / (3.0 * duration)));
            } else if (!pulled) {
                engaged = false;
            } else if (engaged) {
                // the lever position changes the length while it is held
                duration = std::max(0.02, beatsFor(type, stage) * beatSeconds * sampleRate);
            }
            mix = dsp::slew(mix, engaged ? 1.0f : 0.0f, cMix);
            float effL = 0, effR = 0;
            if (engaged || mix > 0.001f) {
                if (type == ReleaseFx::Echo) {
                    // The echo gets the live sound for one repeat, then only repeats and fades.
                    feed = static_cast<float>(std::max(0.0, 1.0 - elapsed / std::max(1.0, duration)));
                    echo.setTime(static_cast<float>(duration));
                    float eL, eR;
                    echo.tick(l * (feed > 0 ? 1.0f : 0.0f), r * (feed > 0 ? 1.0f : 0.0f), 0.62f, 0, 1.0f, eL, eR);
                    effL = eL; effR = eR;
                } else {
                    const double t = std::min(1.0, elapsed / duration);
                    const double wanted = type == ReleaseFx::VinylBrake ? 1.0 - t : -4.0 * spinScale * (1.0 - t);
                    rate = wanted;
                    behind = std::min(static_cast<double>(std::min(filled, size)) - 64.0, behind + (1.0 - rate));
                    behind = std::max(0.0, behind);
                    double position = static_cast<double>(write) - behind;
                    while (position < 0) position += static_cast<double>(size);
                    const auto i0 = static_cast<std::size_t>(position) % size;
                    const auto i1 = (i0 + 1) % size;
                    const auto frac = static_cast<float>(position - std::floor(position));
                    effL = ring[0][i0] + (ring[0][i1] - ring[0][i0]) * frac;
                    effR = ring[1][i0] + (ring[1][i1] - ring[1][i0]) * frac;
                    const float stillness = static_cast<float>(std::min(1.0, std::abs(rate) * 6.0));
                    gain = dsp::slew(gain, stillness, 0.002f);
                    effL *= gain; effR *= gain;
                }
                elapsed += 1.0;
            }
            if (++write >= size) write = 0;
            if (filled < size) ++filled;
            l = l * (1.0f - mix) + effL * mix;
            r = r * (1.0f - mix) + effR * mix;
        }
    };

    // ---- helpers --------------------------------------------------------------------------------
    void syncClock() noexcept
    {
        const auto seq = m_clockSeq.load(std::memory_order_acquire);
        const float bpm = m_bpmShared.load(std::memory_order_relaxed);
        if (bpm > 20.0f && bpm < 400.0f) m_bpm = bpm;
        m_beatPerSample = m_bpm / 60.0 / m_rate;
        if (seq != m_clockSeqSeen) {
            m_clockSeqSeen = seq;
            const double phase = m_phaseShared.load(std::memory_order_relaxed);
            double mine = std::fmod(m_beat, 4.0);
            double error = phase - mine;
            while (error > 2.0) error -= 4.0;
            while (error < -2.0) error += 4.0;
            // follow the deck: a big jump snaps, a small drift is pulled in gently
            m_beat += std::abs(error) > 0.05 ? error : error * 0.25;
        }
    }
    // Peak with a gentle fall, so the meter does not flicker from block to block.
    void publishPeak(float peak, int samples) noexcept
    {
        const float fall = std::pow(0.5f, static_cast<float>(samples) / static_cast<float>(m_rate * 0.25));
        m_peak.store(std::max(peak, m_peak.load(std::memory_order_relaxed) * fall), std::memory_order_relaxed);
    }
    void resetFilters() noexcept
    {
        for (int ch = 0; ch < 2; ++ch) { m_split1[ch].reset(); m_split2[ch].reset(); m_comp[ch].reset(); }
    }
    bool hasVoices() const noexcept { for (const auto& v : m_voices) if (v.active) return true; return false; }
    void recordInput(float l, float r) noexcept
    {
        m_inRing[0][m_inWrite] = l; m_inRing[1][m_inWrite] = r;
        if (++m_inWrite >= m_inRing[0].size()) m_inWrite = 0;
    }
    Hits consumeHits() noexcept
    {
        Hits hits {};
        for (int d = 0; d < kDrums; ++d) {
            const auto count = m_hits[d].load(std::memory_order_acquire);
            if (count != m_hitsSeen[d]) { m_hitsSeen[d] = count; hits[d] = true; }
        }
        return hits;
    }
    void triggerDrum(int drum, float level, float pitch) noexcept
    {
        Voice* slot = nullptr;
        for (int i = 0; i < 2; ++i) {                // two voices per drum
            Voice& v = m_voices[drum * 2 + i];
            if (!v.active) { slot = &v; break; }
        }
        if (!slot) {                                  // steal the older one with a short fade
            Voice& a = m_voices[drum * 2]; Voice& b = m_voices[drum * 2 + 1];
            slot = a.pos > b.pos ? &a : &b;
        }
        slot->data = &m_drum[drum]; slot->pos = 0; slot->ratio = std::exp2(pitch); slot->gain = level; slot->fade = 0.0f;
        slot->active = true; slot->stolen = false;
        // a retrigger fades the other voice of this drum out quickly
        Voice& other = (slot == &m_voices[drum * 2]) ? m_voices[drum * 2 + 1] : m_voices[drum * 2];
        if (other.active) other.stolen = true;
    }
    void renderVoices(float& l, float& r) noexcept
    {
        const float fadeStep = 1.0f / static_cast<float>(m_rate * 0.0025);
        for (auto& v : m_voices) {
            if (!v.active) continue;
            const auto& data = *v.data;
            const auto i0 = static_cast<std::size_t>(v.pos);
            if (i0 + 1 >= data.size()) { v.active = false; continue; }
            const float frac = static_cast<float>(v.pos - static_cast<double>(i0));
            float x = data[i0] + (data[i0 + 1] - data[i0]) * frac;
            v.fade = std::min(1.0f, v.fade + fadeStep);
            float envelope = v.fade;
            if (v.stolen) { v.gain -= fadeStep * 0.9f; if (v.gain <= 0) { v.active = false; continue; } }
            x *= v.gain * envelope * 0.9f;
            l += x; r += x;
            v.pos += v.ratio;
        }
    }
    void updatePadMode(const RmxState& s) noexcept
    {
        // The finger starts the repeat; HOLD only keeps a repeat that is already running.
        if (s.padTouched && !m_state.padTouched) m_padRunning = true;
        if (!s.padTouched && !s.padHold) m_padRunning = false;
        const bool touching = s.padTouched || (s.padHold && m_padRunning);
        if (!touching) {
            if (m_padMode == PadMode::RollLoop || m_padMode == PadMode::RollLive || m_padMode == PadMode::RollPending)
                m_padMode = PadMode::RollFade;
            else if (m_padMode == PadMode::Drum) m_padMode = PadMode::Idle;
            return;
        }
        if (s.pad == PadSource::Roll) {
            if (m_padMode == PadMode::Idle || m_padMode == PadMode::Drum || m_padMode == PadMode::RollFade) {
                m_padMode = PadMode::RollPending;
                m_rollLen = rollBeats(s.padPosition);
                m_rollGainFade = m_padMode == PadMode::RollFade ? m_rollGainFade : 0.0f;
                if (!s.quantize) startRoll();
            }
        } else if (m_padMode != PadMode::Drum) {
            m_padMode = PadMode::Drum;
            m_repeatNext = -1;
        }
    }
    static double rollBeats(float position) noexcept
    {
        static constexpr double kBeats[5] = {0.125, 0.25, 0.5, 1.0, 2.0};
        return kBeats[std::clamp(static_cast<int>(position * 5.0f), 0, 4)];
    }
    static double repeatBeats(float position) noexcept
    {
        static constexpr double kBeats[5] = {0.125, 0.25, 0.5, 1.0, 2.0};   // left to right in beats: 1/32 note ... half note
        return kBeats[std::clamp(static_cast<int>(position * 5.0f), 0, 4)];
    }
    void startRoll() noexcept
    {
        m_rollStart = m_inWrite;
        m_rollRecorded = 0;
        m_rollPos = 0;
        m_padMode = PadMode::RollLive;
    }
    void runDrumRepeat(const RmxState& s, double beat) noexcept
    {
        if (m_padMode != PadMode::Drum) return;
        const int drum = static_cast<int>(s.pad) - 1;
        if (drum < 0 || drum >= kDrums) return;
        const double period = repeatBeats(s.padPosition);
        if (m_repeatNext < 0) {
            m_repeatNext = s.quantize ? std::ceil(beat / period - 1e-9) * period : beat;
            m_repeatPeriod = period;
        } else if (period != m_repeatPeriod) {
            // The finger moved to another field: the new rate starts at the next point of its own grid.
            m_repeatPeriod = period;
            m_repeatNext = s.quantize ? std::ceil(beat / period - 1e-9) * period : std::max(beat, m_repeatLast + period);
        }
        if (beat >= m_repeatNext - 1e-9) {
            triggerDrum(drum, s.padLevel, s.padPitch);
            m_repeatCount.fetch_add(1, std::memory_order_relaxed);
            m_repeatLast = m_repeatNext;
            m_repeatNext += period;
            if (m_repeatNext <= beat) m_repeatNext = s.quantize ? (std::floor(beat / period) + 1.0) * period : beat + period;
        }
    }
    // Returns the gain of the track while a roll is running.
    float runRoll(const RmxState& s, double beat, float& loopL, float& loopR) noexcept
    {
        const float fadeStep = 1.0f / static_cast<float>(m_rate * 0.005);
        const std::size_t size = m_inRing[0].size();
        switch (m_padMode) {
        case PadMode::RollPending: {
            const double len = rollBeats(s.padPosition);
            const double boundary = std::floor(beat / len) * len;
            if (beat - boundary < m_beatPerSample * 1.5 && beat >= boundary) startRoll();
            break; }
        case PadMode::RollLive:
            m_rollRecorded++;
            m_rollLen = rollBeats(s.padPosition);
            if (static_cast<double>(m_rollRecorded) >= m_rollLen / m_beatPerSample) { m_padMode = PadMode::RollLoop; m_rollPos = 0; }
            break;
        case PadMode::RollLoop: case PadMode::RollFade: {
            const auto lenFrames = static_cast<std::size_t>(std::max(16.0, std::min(rollBeats(s.padPosition) / m_beatPerSample,
                                       static_cast<double>(std::min<std::size_t>(m_rollRecorded, size - 8)))));
            if (m_rollPos >= lenFrames) m_rollPos = 0;
            const std::size_t index = (m_rollStart + m_rollPos) % size;
            m_rollGainFade = std::clamp(m_rollGainFade + (m_padMode == PadMode::RollLoop ? fadeStep : -fadeStep), 0.0f, 1.0f);
            loopL = m_inRing[0][index] * m_rollGainFade; loopR = m_inRing[1][index] * m_rollGainFade;
            ++m_rollPos;
            if (m_padMode == PadMode::RollFade && m_rollGainFade <= 0) m_padMode = PadMode::Idle;
            break; }
        default: break;
        }
        const bool loopHeard = m_padMode == PadMode::RollLoop || m_padMode == PadMode::RollFade;
        const float target = loopHeard ? 1.0f - std::clamp(s.padLevel, 0.0f, 1.0f) : 1.0f;
        m_trackGain = dsp::slew(m_trackGain, target, dsp::coefficientFor(0.010, m_rate));
        return m_trackGain;
    }
    void runOverdub(const RmxState& s, double beat) noexcept
    {
        if (s.overdub != Overdub::Running || m_eventCount == 0) { m_lastPhase = std::fmod(beat, 4.0); return; }
        const double phase = std::fmod(beat, 4.0);
        for (int e = 0; e < m_eventCount; ++e) {
            if (m_events[e].drum < 0) continue;
            const double at = m_events[e].beat;
            const bool crossed = phase >= m_lastPhase ? (at > m_lastPhase && at <= phase) : (at > m_lastPhase || at <= phase);
            if (crossed && !(m_muteMask.load(std::memory_order_relaxed) & (1 << m_events[e].drum))) triggerDrum(m_events[e].drum, s.padLevel, m_events[e].pitch);
        }
        m_lastPhase = phase;
    }

    // ---- isolate --------------------------------------------------------------------------------
    static float dbGain(float k) noexcept   // -1..1 -> -inf..+6 dB
    {
        if (k <= -0.985f) return 0.0f;
        return k < 0 ? std::pow(10.0f, k * 60.0f / 20.0f * 0.9f) * (1.0f + k) : std::pow(10.0f, k * 6.0f / 20.0f);
    }
    void runIsolate(IsolateFx mode, double beat, float& l, float& r) noexcept
    {
        if (mode == IsolateFx::None) {
            for (auto& b : m_band) { b.rolling = false; b.rollIndex = -1; }
            return;
        }
        float in[2] = {l, r};
        float bands[3][2];
        for (int ch = 0; ch < 2; ++ch) {
            const float low = m_split1[ch].low(in[ch]);
            const float rest = m_split1[ch].high(in[ch]);
            const float mid = m_split2[ch].low(rest);
            const float high = m_split2[ch].high(rest);
            const float lowAp = m_comp[ch].low(low) + m_comp[ch].high(low);
            bands[0][ch] = lowAp; bands[1][ch] = mid; bands[2][ch] = high;
        }
        const float dead = 0.03f;
        const float rateF = static_cast<float>(m_rate);
        const double beatSeconds = 60.0 / std::max(40.0, m_bpm);
        if (mode == IsolateFx::CutAdd) {
            // CUT: low left ducks the bass, mid/hi left keep only the top (high-pass) or the lows (low-pass).
            const float cutLow = m_k[0] < -dead ? 1.0f + m_k[0] : 1.0f;
            const float cutMid = m_k[1] < -dead ? -m_k[1] : 0.0f, cutHi = m_k[2] < -dead ? -m_k[2] : 0.0f;
            for (int ch = 0; ch < 2; ++ch) bands[0][ch] *= cutLow;
            if (cutMid > 0 || cutHi > 0) {
                const float hpf = 60.0f * std::pow(80.0f, cutMid), lpf = 20000.0f * std::pow(0.02f, cutHi);
                for (int ch = 0; ch < 2; ++ch) {
                    m_cutHp[ch].set(hpf, rateF); m_cutLp[ch].set(lpf, rateF);
                    const float top = bands[1][ch] + bands[2][ch];
                    float y = top;
                    if (cutMid > 0) y = m_cutHp[ch].tick(y).hp;
                    if (cutHi > 0) y = m_cutLp[ch].tick(y).lp;
                    const float share = bands[1][ch] + bands[2][ch] != 0 ? 1.0f : 0.0f;
                    bands[1][ch] = y * 0.5f * share; bands[2][ch] = y * 0.5f * share;
                }
            }
        }
        for (int b = 0; b < 3; ++b) {
            Band& band = m_band[b];
            const float k = m_k[b];
            for (int ch = 0; ch < 2; ++ch) band.delay[ch].push(bands[b][ch]);   // always listening, ready for ADD
            if (mode == IsolateFx::Isolator) {
                const float g = std::abs(k) < dead ? 1.0f : dbGain(k);
                for (int ch = 0; ch < 2; ++ch) bands[b][ch] *= g;
            } else if (mode == IsolateFx::CutAdd) {
                if (k > dead) {
                    const float samples = static_cast<float>(0.125 * beatSeconds * m_rate);
                    for (int ch = 0; ch < 2; ++ch) bands[b][ch] += band.delay[ch].read(samples) * k * 1.2f;
                }
            } else if (mode == IsolateFx::TransRoll) {
                for (int ch = 0; ch < 2; ++ch) { band.ring[ch].push(bands[b][ch]); }
                if (k < -dead) {                                       // TRANS
                    band.rolling = false;
                    static constexpr double kPeriod[5] = {1.0, 0.5, 0.25, 0.125, 0.0625};
                    const double period = kPeriod[std::clamp(static_cast<int>(-k * 5.0f), 0, 4)];
                    const bool open = std::fmod(beat / period, 1.0) < 0.5;
                    band.transGate = dsp::slew(band.transGate, open ? 1.0f : 0.0f, dsp::coefficientFor(0.003, m_rate));
                    for (int ch = 0; ch < 2; ++ch) bands[b][ch] *= band.transGate;
                } else if (k > dead) {                                  // ROLL
                    static constexpr double kLen[5] = {2.0, 1.0, 0.5, 0.25, 0.125};
                    const int index = std::clamp(static_cast<int>(k * 5.0f), 0, 4);
                    const auto frames = static_cast<std::size_t>(std::max(16.0, kLen[index] * beatSeconds * m_rate));
                    const std::size_t ringSize = band.ring[0].buffer.size();
                    if (!band.rolling) {
                        band.rolling = true; band.rollStart = band.ring[0].write; band.rollPos = 0; band.recorded = 0;
                        band.rollLen = frames; band.liveLeft = frames;
                    }
                    ++band.recorded;
                    band.rollLen = std::min(frames, std::min(band.recorded, ringSize - 8));
                    if (band.liveLeft > 0) --band.liveLeft;        // the first pass is still the live sound
                    else {
                        if (band.rollPos >= band.rollLen) band.rollPos = 0;
                        std::size_t at = (band.rollStart + band.rollPos) % ringSize;
                        for (int ch = 0; ch < 2; ++ch) bands[b][ch] = band.ring[ch].buffer[at];
                        ++band.rollPos;
                    }
                    band.transGate = 1.0f;
                } else { band.rolling = false; band.transGate = dsp::slew(band.transGate, 1.0f, 0.01f); }
            } else if (mode == IsolateFx::GateDrive) {
                if (k < -dead) {                                        // GATE
                    const float level = std::max(std::abs(bands[b][0]), std::abs(bands[b][1]));
                    band.env += (level > band.env ? 0.2f : 0.0004f) * (level - band.env);
                    const float threshold = -k * 0.25f;
                    if (band.env > threshold) band.open = true; else if (band.env < threshold * 0.7f) band.open = false;
                    band.gate = dsp::slew(band.gate, band.open ? 1.0f : 0.0f, dsp::coefficientFor(0.004, m_rate));
                    for (int ch = 0; ch < 2; ++ch) bands[b][ch] *= band.gate;
                } else if (k > dead) {                                  // DRIVE
                    const float d = 1.0f + k * 14.0f;
                    for (int ch = 0; ch < 2; ++ch) bands[b][ch] = std::tanh(bands[b][ch] * d) / std::sqrt(d);
                } else { band.gate = dsp::slew(band.gate, 1.0f, 0.01f); band.open = true; }
            }
        }
        l = bands[0][0] + bands[1][0] + bands[2][0];
        r = bands[0][1] + bands[1][1] + bands[2][1];
    }

    // ---- members --------------------------------------------------------------------------------
    double m_rate = 48000;
    int m_block = 512;
    bool m_ready = false;
    RmxState m_shared {};
    RmxState m_state {};
    std::atomic<std::uint32_t> m_seq {0};
    std::atomic<float> m_bpmShared {120.0f}, m_phaseShared {0.0f};
    std::atomic<std::uint32_t> m_clockSeq {0};
    std::uint32_t m_clockSeqSeen = 0;
    double m_bpm = 120.0, m_beat = 0.0, m_beatPerSample = 120.0 / 60.0 / 48000.0;
    std::atomic<std::uint32_t> m_hits[kDrums] {};
    std::uint32_t m_hitsSeen[kDrums] {};
    std::atomic<int> m_deleteMask {0};
    std::atomic<float> m_peak {0.0f};
    std::atomic<bool> m_releaseActive {false};

    std::array<Band, 3> m_band;
    dsp::Lr4 m_split1[2], m_split2[2], m_comp[2];
    dsp::Svf m_cutHp[2], m_cutLp[2];
    float m_k[3] = {0, 0, 0};
    float m_level = 0.75f, m_pitch = 0.0f, m_outLevel = 1.0f, m_trackGain = 1.0f;

    SceneUnit m_scene;
    ReleaseUnit m_release;

    std::vector<float> m_inRing[2];
    std::size_t m_inWrite = 0;
    std::vector<float> m_drum[kDrums];
    std::array<Voice, kDrums * 2> m_voices {};
    PadMode m_padMode = PadMode::Idle;
    double m_repeatNext = -1, m_rollLen = 0.5, m_repeatPeriod = 0, m_repeatLast = 0;
    bool m_padRunning = false;
    std::atomic<unsigned> m_repeatCount {0};
    std::atomic<int> m_muteMask {0};
    std::atomic<bool> m_enabled {false};
    std::atomic<int> m_deckMask {0};   // no deck until the user picks it
    std::size_t m_rollStart = 0, m_rollRecorded = 0, m_rollPos = 0;
    float m_rollGainFade = 0.0f;
    std::array<Event, kMaxEvents> m_events {};
    int m_eventCount = 0;
    double m_lastPhase = 0.0;
};

} // namespace brockdj::rmx
