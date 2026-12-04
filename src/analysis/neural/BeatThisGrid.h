#pragma once

#include "analysis/AnalysisTypes.h"
#include "analysis/neural/BeatThis.h"

namespace analysis { struct ElectronicFeatures; }

namespace analysis::beat_this {

BeatGridFitResult fitGrid(const Peaks& peaks, const AnalysisFeatures& features,
                         AnalysisOptions options, double duration, const ElectronicFeatures* electronic = nullptr);

} // namespace analysis::beat_this
