#pragma once

#include "analysis/AnalysisTypes.h"
#include "analysis/neural/BeatThis.h"

namespace analysis { struct ElectronicFeatures; }

namespace analysis::beat_this {

struct FitEvidence {
    double neuralBpm = 0, dspBpm = 0, residualMs = 0;
    float tempoSupport = 0, timingSupport = 0;
    int subdivision = 1, removed = 0;
    bool acousticPhase = false;
};

BeatGridFitResult fitGrid(const Peaks& peaks, const AnalysisFeatures& features,
                         AnalysisOptions options, double duration, const ElectronicFeatures* electronic = nullptr,
                         const BeatGridFitResult* dsp = nullptr, FitEvidence* evidence = nullptr);

} // namespace analysis::beat_this
