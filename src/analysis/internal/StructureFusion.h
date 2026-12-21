#pragma once

#include "analysis/AnalysisTypes.h"
#include "analysis/internal/VocalActivity.h"
#include "analysis/neural/LinkSeg.h"

namespace analysis {

std::vector<TrackSegment> fuseStructure(const linkseg::Result& network,
                                       const AnalysisFeatures& features,
                                       std::span<const TrackSegment> dsp,
                                       const vocal::Timeline& vocals);
// Only interior, sustained changes on a supported downbeat may extend a
// section's phrase map. Existing DSP and off-grid boundaries take priority.
void addVocalPhrases(TrackSegment& section, std::span<const BeatMarker> grid,
                     const vocal::Timeline& vocals);
QVariantMap vocalEvidence(const vocal::Summary& evidence);

} // namespace analysis
