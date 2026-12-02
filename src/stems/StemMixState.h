#pragma once

#include "stems/StemTrackData.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>

namespace brockdj::stems {

// Retain the original mix at common gain, and apply only gain differences
// to the actual model outputs. A solo therefore contains exactly one stem;
// residual model error is never assigned to melody. At unity this is bit exact.
[[nodiscard]] inline float remixSample(float mix, float vocals, float melody, float bass, float drums,
                                       const std::array<float, kStemCount>& gains) noexcept
{
    const float common = *std::min_element(gains.begin(), gains.end());
    return common * mix
        + (gains[static_cast<int>(Stem::Vocals)] - common) * vocals
        + (gains[static_cast<int>(Stem::Melody)] - common) * melody
        + (gains[static_cast<int>(Stem::Bass)] - common) * bass
        + (gains[static_cast<int>(Stem::Drums)] - common) * drums;
}

[[nodiscard]] inline bool isUnity(const std::array<float, kStemCount>& gains) noexcept
{
    for (float gain : gains)
        if (gain != 1.0f)
            return false;
    return true;
}

// Per-deck stem state shared by the control thread, the separation worker and
// the audio thread. The audio thread never touches shared_ptr reference counts:
// it registers as a reader, loads a raw pointer, and the publisher waits for
// readers to drain before releasing a retired track.
class StemMixState final
{
public:
    StemMixState()
    {
        for (auto& gain : m_targetGains)
            gain.store(1.0f, std::memory_order_relaxed);
    }

    void publish(std::shared_ptr<StemTrackData> data)
    {
        std::shared_ptr<StemTrackData> retired;
        {
            std::lock_guard lock(m_publishMutex);
            retired = std::move(m_owner);
            m_owner = std::move(data);
            m_current.store(m_owner.get(), std::memory_order_seq_cst);
            while (m_readers.load(std::memory_order_seq_cst) != 0)
                std::this_thread::yield();
        }
        m_epoch.fetch_add(1, std::memory_order_release);
    }

    [[nodiscard]] std::shared_ptr<StemTrackData> current() const
    {
        std::lock_guard lock(m_publishMutex);
        return m_owner;
    }

    void setGain(Stem stem, float gain) noexcept
    {
        // A manual stem edit takes only this part out of an active FX group.
        // Other parts keep their tail/mute and their previous user gains.
        unsigned mask = effectMask();
        for (int effect = 0; effect < 4; ++effect) {
            if (!(mask & (1u << effect))) continue;
            const unsigned members = effectMembers(effect) & ~(1u << static_cast<int>(stem));
            m_effectMembers[effect].store(members, std::memory_order_relaxed);
            if (!members) mask &= ~(1u << effect);
        }
        m_targetGains[static_cast<int>(stem)].store(std::clamp(gain, 0.0f, 2.0f), std::memory_order_relaxed);
        m_effectMask.store(mask, std::memory_order_release);
        m_epoch.fetch_add(1, std::memory_order_release);
    }
    [[nodiscard]] float gain(Stem stem) const noexcept
    {
        const unsigned mask = effectMask();
        for (int effect = 0; effect < 4; ++effect)
            if ((mask & (1u << effect)) && (effectMembers(effect) & (1u << static_cast<int>(stem)))) return 0.0f;
        return m_targetGains[static_cast<int>(stem)].load(std::memory_order_relaxed);
    }
    void resetGains() noexcept
    {
        m_effectMask.store(0, std::memory_order_release);
        for (auto& gain : m_targetGains)
            gain.store(1.0f, std::memory_order_relaxed);
        m_epoch.fetch_add(1, std::memory_order_release);
    }
    [[nodiscard]] std::array<float, kStemCount> targetGains() const noexcept
    {
        std::array<float, kStemCount> gains {};
        for (int i = 0; i < kStemCount; ++i)
            gains[static_cast<std::size_t>(i)] = m_targetGains[static_cast<std::size_t>(i)].load(std::memory_order_relaxed);
        return gains;
    }
    // Changes on any gain edit or track publication.
    [[nodiscard]] std::uint64_t epoch() const noexcept { return m_epoch.load(std::memory_order_acquire); }

    // FX 0: vocal echo, 1: instrumental echo, 2: instrumental brake,
    // 3: drums echo. Overlapping instrumental effects replace one another.
    [[nodiscard]] unsigned effectMask() const noexcept { return m_effectMask.load(std::memory_order_acquire); }
    [[nodiscard]] unsigned effectMembers(int effect) const noexcept
    {
        return m_effectMembers[effect].load(std::memory_order_relaxed);
    }
    [[nodiscard]] std::array<float, kStemCount> audibleGains() const noexcept
    {
        std::array<float, kStemCount> gains {};
        for (int i = 0; i < kStemCount; ++i) gains[i] = gain(static_cast<Stem>(i));
        return gains;
    }
    void toggleEffect(int effect, double beatSeconds, double startSeconds = -1.0) noexcept
    {
        if (effect < 0 || effect >= 4) return;
        unsigned mask = effectMask();
        if (mask & (1u << effect)) mask &= ~(1u << effect);
        else {
            static constexpr std::array<unsigned, 4> groups {1u, 14u, 14u, 8u};
            unsigned members = 0;
            const auto gains = targetGains();
            for (int i = 0; i < kStemCount; ++i)
                if (gains[i] > 0.0f) members |= (1u << i) & groups[effect];
            if (!members) return; // nothing audible to echo/brake
            if (effect != 0) mask &= 1u;
            m_effectMembers[effect].store(members, std::memory_order_relaxed);
            m_effectStart[effect].store(std::isfinite(startSeconds) ? startSeconds : -1.0, std::memory_order_relaxed);
            m_effectBeat[effect].store(std::isfinite(beatSeconds) ? std::clamp(beatSeconds, 0.2, 3.0) : 0.5,
                                       std::memory_order_relaxed);
            mask |= 1u << effect;
        }
        m_effectMask.store(mask, std::memory_order_release);
        m_epoch.fetch_add(1, std::memory_order_release);
    }

private:
    friend class StemReadScope;
    std::array<std::atomic<double>, 4> m_effectStart {{-1.0, -1.0, -1.0, -1.0}};
    std::array<std::atomic<double>, 4> m_effectBeat {{0.5, 0.5, 0.5, 0.5}};
    std::atomic<unsigned> m_effectMask {0};
    std::array<std::atomic<unsigned>, 4> m_effectMembers {{0, 0, 0, 0}};
    mutable std::mutex m_publishMutex;
    std::shared_ptr<StemTrackData> m_owner;
    std::atomic<StemTrackData*> m_current { nullptr };
    std::atomic<std::uint32_t> m_readers { 0 };
    std::array<std::atomic<float>, kStemCount> m_targetGains;
    std::atomic<std::uint64_t> m_epoch { 0 };
};

// Consumer-owned gain smoother: ramps towards the target gains so stem mutes
// fade over ~15 ms instead of clicking.
struct StemGainSmoother {
    std::array<float, kStemCount> gains { 1.0f, 1.0f, 1.0f, 1.0f };
    float step = 1.0f / 660.0f;
    float availability = 0.0f;
    std::array<std::array<float, kStemCount>, 4> effectAmounts {};

    void prepare(double sampleRate) noexcept
    {
        step = static_cast<float>(1.0 / std::max(1.0, sampleRate * 0.015));
    }
    void snap(const std::array<float, kStemCount>& targets) noexcept { gains = targets; }
    void advance(const std::array<float, kStemCount>& targets) noexcept
    {
        for (std::size_t i = 0; i < gains.size(); ++i)
            gains[i] += std::clamp(targets[i] - gains[i], -step, step);
    }
    void advanceAvailability(bool ready) noexcept
    {
        availability = std::clamp(availability + (ready ? step : -step), 0.0f, 1.0f);
    }
};

// Realtime, lock-free view used for one audio block.
class StemReadScope final
{
public:
    StemReadScope(StemMixState* state, StemGainSmoother& smoother, std::uint64_t trackId) noexcept
        : m_state(state), m_smoother(smoother)
    {
        if (!m_state)
            return;
        m_state->m_readers.fetch_add(1, std::memory_order_seq_cst);
        m_data = m_state->m_current.load(std::memory_order_seq_cst);
        if (m_data && m_data->trackId() != trackId) {
            m_data = nullptr;
            return;
        }
        if (m_data) {
            m_allReady = m_data->complete();
            m_edgeFadeSamples = std::clamp<std::int64_t>(
                static_cast<std::int64_t>(m_data->sampleRate() * 0.015), 1, kReadyBlockSamples);
        }
        m_targets = m_state->targetGains();
        m_effectMask = m_state->effectMask();
        for (int i = 0; i < 4; ++i) {
            m_effectMembers[i] = m_state->effectMembers(i);
            m_effectStart[i] = m_state->m_effectStart[i].load(std::memory_order_relaxed);
            m_effectBeat[i] = m_state->m_effectBeat[i].load(std::memory_order_relaxed);
        }
        if (!m_data)
            m_smoother.availability = 0.0f;
        const bool effectFading = std::any_of(m_smoother.effectAmounts.begin(), m_smoother.effectAmounts.end(),
            [](const auto& amounts) { return std::any_of(amounts.begin(), amounts.end(),
                                                       [](float value) { return value > 0.0f; }); });
        m_active = m_effectMask || effectFading || !(isUnity(m_targets) && isUnity(m_smoother.gains));
    }
    ~StemReadScope()
    {
        if (m_state)
            m_state->m_readers.fetch_sub(1, std::memory_order_release);
    }
    StemReadScope(const StemReadScope&) = delete;
    StemReadScope& operator=(const StemReadScope&) = delete;

    [[nodiscard]] bool active() const noexcept { return m_active; }
    [[nodiscard]] const StemTrackData* data() const noexcept { return m_data; }

    // Once per output frame while active.
    void advance(std::int64_t sample) noexcept
    {
        m_smoother.advance(m_targets);
        for (int i = 0; i < 4; ++i) {
            for (int stem = 0; stem < kStemCount; ++stem) {
                const float target = (m_effectMask & (1u << i)) && (m_effectMembers[i] & (1u << stem)) ? 1.0f : 0.0f;
                auto& amount = m_smoother.effectAmounts[i][stem];
                amount += std::clamp(target - amount, -m_smoother.step, m_smoother.step);
            }
        }
        m_smoother.advanceAvailability(m_data && m_data->isReady(sample));
    }
    // Scratch windows are copied in bulk; they use the target gains directly.
    void snapToTargets() noexcept
    {
        m_smoother.snap(m_targets);
        m_smoother.availability = 1.0f;
        for (int i = 0; i < 4; ++i)
            for (int stem = 0; stem < kStemCount; ++stem)
                m_smoother.effectAmounts[i][stem] = (m_effectMask & (1u << i)) && (m_effectMembers[i] & (1u << stem)) ? 1.0f : 0.0f;
    }

    [[nodiscard]] float apply(std::int64_t sample, int channel, float mix,
        const std::array<float, kStemCount>* selectedWeights = nullptr, float* selected = nullptr) noexcept
    {
        if (selected)
            *selected = 0.0f;
        if (!m_active && (!selected || !m_data))
            return mix;
        const bool ready = m_data && m_data->isReady(sample);
        const int ch = channel > 0 ? 1 : 0;
        auto dryGains = m_smoother.gains;
        float wet = 0.0f;
        for (int effect = 0; effect < 4; ++effect) {
            const auto& amounts = m_smoother.effectAmounts[effect];
            if (std::none_of(amounts.begin(), amounts.end(), [](float value) { return value > 0.0f; })) continue;
            double& start = m_effectStart[effect];
            const double now = m_data ? sample / m_data->sampleRate() : 0.0;
            if (ready && start < 0.0) {
                double expected = -1.0;
                m_state->m_effectStart[effect].compare_exchange_strong(expected, now, std::memory_order_relaxed);
                start = expected < 0.0 ? now : expected;
            }
            if (m_data && now < start) continue; // read-ahead/interpolation before the trigger
            for (int stem = 0; stem < kStemCount; ++stem) {
                const float amount = amounts[stem];
                if (amount <= 0.0f) continue;
                // Old/new overlapping FX crossfade with a shared dry budget;
                // multiplying suppressions would add extra dry signal midway.
                dryGains[stem] = std::max(0.0f, dryGains[stem] - m_smoother.gains[stem] * amount);
            }
            if (ready)
                wet += renderEffect(effect, ch, now - start);
        }
        // Only the gain common to every stem can be rendered from the original
        // mix. Use it at the edges too, so the fade never brings a mute back.
        const float fallback = *std::min_element(dryGains.begin(), dryGains.end()) * mix;
        if (!ready)
            return fallback;

        float weight = m_smoother.availability;
        if (!m_allReady) {
            const auto blockStart = (sample / kReadyBlockSamples) * kReadyBlockSamples;
            const auto blockEnd = std::min(blockStart + kReadyBlockSamples, m_data->length());
            if (sample - blockStart < m_edgeFadeSamples && blockStart > 0
                && !m_data->isReady(blockStart - 1)) {
                weight = std::min(weight, static_cast<float>(sample - blockStart)
                                          / static_cast<float>(m_edgeFadeSamples));
            }
            if (blockEnd - sample <= m_edgeFadeSamples && blockEnd < m_data->length()
                && !m_data->isReady(blockEnd)) {
                weight = std::min(weight, static_cast<float>(blockEnd - sample)
                                          / static_cast<float>(m_edgeFadeSamples));
            }
        }
        const std::array<float, kStemCount> parts {
            m_data->stored(StoredStem::Vocals, ch, sample), m_data->stored(StoredStem::Melody, ch, sample),
            m_data->stored(StoredStem::Bass, ch, sample), m_data->stored(StoredStem::Drums, ch, sample)
        };
        if (selected && selectedWeights) {
            for (std::size_t part = 0; part < parts.size(); ++part)
                *selected += parts[part] * dryGains[part] * (*selectedWeights)[part];
            *selected *= weight;
        }
        if (!m_active)
            return mix;
        const float separated = wet + remixSample(mix, parts[0], parts[1], parts[2], parts[3], dryGains);
        return std::lerp(fallback, separated, weight);
    }

private:
    [[nodiscard]] float renderEffect(int effect, int channel, double elapsed) const noexcept
    {
        const double start = m_effectStart[effect];
        const double period = m_effectBeat[effect];
        double sourceTime = 0.0;
        float envelope = 0.0f;
        if (effect == 2) {
            const double duration = std::clamp(period * 2.0, 0.3, 2.0);
            const double t = std::min(elapsed / duration, 1.0);
            sourceTime = start + duration * (t - 0.5 * t * t);
            envelope = static_cast<float>(std::sqrt(1.0 - t));
        } else if (elapsed < period * 8.0) {
            const double phase = std::fmod(elapsed, period);
            sourceTime = start - period + phase;
            const double edge = std::min(0.005, period * 0.02);
            envelope = static_cast<float>(std::exp(-elapsed / (period * 1.8))
                * std::clamp(std::min(phase, period - phase) / edge, 0.0, 1.0));
        }
        if (envelope <= 0.0f)
            return 0.0f;

        const auto& amounts = m_smoother.effectAmounts[effect];
        float wet = 0.0f;
        for (int stem = 0; stem < kStemCount; ++stem)
            if (amounts[stem] > 0.0f)
                wet += amounts[stem] * m_smoother.gains[stem] * envelope * effectSample(stem, channel, sourceTime);
        return wet;
    }

    [[nodiscard]] float effectSample(int stem, int channel, double time) const noexcept
    {
        const double position = time * m_data->sampleRate();
        if (position < 0 || position >= m_data->length() - 1) return 0.0f;
        const auto first = static_cast<std::int64_t>(position);
        if (!m_data->isReady(first) || !m_data->isReady(first + 1)) return 0.0f;
        static constexpr std::array<StoredStem, 4> stored {
            StoredStem::Vocals, StoredStem::Melody, StoredStem::Bass, StoredStem::Drums};
        return std::lerp(m_data->stored(stored[stem], channel, first),
                         m_data->stored(stored[stem], channel, first + 1),
                         static_cast<float>(position - first));
    }
    unsigned m_effectMask = 0;
    std::array<unsigned, 4> m_effectMembers {};
    std::array<double, 4> m_effectStart {};
    std::array<double, 4> m_effectBeat {};
    StemMixState* m_state = nullptr;
    StemGainSmoother& m_smoother;
    const StemTrackData* m_data = nullptr;
    std::array<float, kStemCount> m_targets {};
    std::int64_t m_edgeFadeSamples = 1;
    bool m_allReady = false;
    bool m_active = false;
};

} // namespace brockdj::stems
