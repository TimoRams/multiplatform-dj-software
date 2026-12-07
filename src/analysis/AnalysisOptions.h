#pragma once

#include <QString>
#include <algorithm>
#include <cmath>

namespace analysis {
enum class AnalysisProfile { Electronic, Legacy };
enum class BeatEngine { Classic, Small, Full };

inline QString beatEngineName(BeatEngine engine)
{
    switch (engine) {
    case BeatEngine::Small: return QStringLiteral("Beat This! Small");
    case BeatEngine::Full: return QStringLiteral("Beat This! Full");
    case BeatEngine::Classic: return QStringLiteral("Classic DSP");
    }
    return {};
}

struct AnalysisOptions {
    AnalysisProfile profile = AnalysisProfile::Electronic;
    double minBpm = 48.0;
    double maxBpm = 255.0;
    BeatEngine beatEngine = BeatEngine::Classic;

    [[nodiscard]] AnalysisOptions normalized() const noexcept {
        auto value = *this;
        value.minBpm = std::clamp(std::isfinite(minBpm) ? minBpm : 48.0, 30.0, 299.0);
        value.maxBpm = std::clamp(std::isfinite(maxBpm) ? maxBpm : 255.0, value.minBpm + 1.0, 300.0);
        return value;
    }
    [[nodiscard]] QString dspFingerprint() const {
        const auto value = normalized();
        return QStringLiteral("%1-v1:%2:%3")
            .arg(profile == AnalysisProfile::Electronic ? QStringLiteral("electronic") : QStringLiteral("legacy"))
            .arg(value.minBpm, 0, 'g', 17).arg(value.maxBpm, 0, 'g', 17);
    }
    [[nodiscard]] QString fingerprint() const {
        const auto dsp = dspFingerprint();
        switch (beatEngine) {
        case BeatEngine::Small: return dsp + QStringLiteral(":beat-this-small0-53fda6e9-v2");
        case BeatEngine::Full: return dsp + QStringLiteral(":beat-this-final0-a7e2c68b-v2");
        case BeatEngine::Classic: return dsp;
        }
        return dsp;
    }
    [[nodiscard]] QString fallbackFingerprint(const QString& actual) const {
        return actual.section(QStringLiteral("|fallback-for="), 0, 0)
            + QStringLiteral("|fallback-for=") + fingerprint();
    }
    [[nodiscard]] bool needsHybridGrid(const QString& cachedFingerprint) const {
        return beatEngine != BeatEngine::Classic && cachedFingerprint != fingerprint()
            && !cachedFingerprint.endsWith(QStringLiteral("|fallback-for=") + fingerprint());
    }
};
}
