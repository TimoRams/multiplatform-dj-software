#pragma once

#include "analysis/AnalysisTypes.h"
#include <juce_audio_formats/juce_audio_formats.h>
#include <functional>
#include <memory>
#include <cstdint>
#include <array>
#include <QVariantMap>
#include <span>

namespace analysis {
namespace detail {
struct PhaseHit {
    double time;
    double weight;
};
inline constexpr int kPhaseCount = 128;
int selectBeatPhase(std::span<const PhaseHit> hits, double period);
}

struct ElectronicFeatures {
    AnalysisFeatures rhythm;
    double attackStep = 44.0 / 44100.0;
    std::vector<float> attacks;
    std::vector<std::array<float, 12>> bands;
    std::array<double, 36> chroma{};
    std::vector<std::array<double, 36>> localChroma;
};
struct ElectronicKey {
    QString camelot;
    QVariantMap evidence;
    float confidence = 0.0f;
};
using AnalysisCooperate = std::function<bool()>;
ElectronicFeatures extractElectronicFeatures(juce::AudioFormatReader& reader,
    const AnalysisCooperate& cooperate = {}, const std::function<void(double)>& progress = {});
// Scores both beat-aligned and half-beat bar starts.
struct ElectronicBarPhase {
    int halfBeatIndex = 0;
    float confidence = 0.0f;
};
ElectronicBarPhase scoreElectronicBarPhase(const ElectronicFeatures& features,
                                           const std::vector<BeatMarker>& beats);
BeatGridFitResult fitElectronicGrid(const ElectronicFeatures& features, AnalysisOptions options = {},
    const AnalysisCooperate& cooperate = {});
// Single-use consumer of a complete planar stem cache. The caller discards
// provisional features on cancellation, stale identity or checksum failure.
class StemHarmony {
public:
    StemHarmony(double sampleRate, std::int64_t length);
    ~StemHarmony();
    void append(std::span<const std::int16_t> pcm);
    struct Block {
        std::array<double, 36> chroma{};
        double energy = 0;
    };
    using Blocks = std::array<std::vector<Block>, 3>; // melody, bass, vocals
    const Blocks* completeBlocks() const;
private:
    struct Reader;
    std::unique_ptr<Reader> reader;
};
ElectronicKey detectElectronicKey(const ElectronicFeatures& features,
                                  const StemHarmony::Blocks* stems = nullptr);
}
