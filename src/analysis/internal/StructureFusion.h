#pragma once

#include "analysis/AnalysisTypes.h"
#include "analysis/internal/VocalActivity.h"
#include "analysis/neural/LinkSeg.h"

namespace analysis {

std::vector<TrackSegment> fuseStructure(const linkseg::Result& network,
                                       const AnalysisFeatures& features,
                                       std::span<const TrackSegment> dsp,
                                       const vocal::Timeline& vocals);
QVariantMap vocalEvidence(const vocal::Summary& evidence);

} // namespace analysis
