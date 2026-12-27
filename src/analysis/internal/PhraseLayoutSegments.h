#pragma once

#include "analysis/PhraseLayout.h"
#include "domain/DomainTypes.h"
#include "domain/TrackData.h"

#include <QVariantMap>

#include <algorithm>
#include <cmath>
#include <functional>
#include <span>
#include <vector>

namespace analysis {

// Applies brockdj::structure::layoutPhrases to track segments: snaps the sections to
// the bar grid, names them from their energy, merges equal neighbours and absorbs
// parts shorter than eight bars. `vocalsFor(start, end)` optionally refreshes the
// vocal evidence of the merged parts.
inline std::vector<TrackSegment> layoutPhrases(std::vector<TrackSegment> sections, std::span<const TrackData::BeatMarker> grid,
                                               double durationSec,
                                               const std::function<QVariantMap(double, double)>& vocalsFor = {})
{
    namespace st = brockdj::structure;
    std::vector<double> downbeats;
    for (const auto& marker : grid)
        if (marker.isBeat && marker.isDownbeat) downbeats.push_back(marker.positionSec);

    std::vector<st::LayoutSection> input;
    input.reserve(sections.size());
    for (const auto& section : sections) {
        st::LayoutSection item;
        item.start = section.startTime;
        item.end = section.endTime;
        item.label = section.label.toStdString();
        item.confidence = section.confidence;
        item.activation = section.boundaryActivation;
        const auto evidence = section.structureEvidence;
        const auto classification = evidence.value(QStringLiteral("classification")).toMap();
        item.modelLabel = classification.value(QStringLiteral("finalLabel")).toString().toStdString();
        if (evidence.contains(QStringLiteral("meanRms"))) {
            item.hasEnergy = true;
            item.rms = evidence.value(QStringLiteral("meanRms")).toDouble();
            item.low = evidence.value(QStringLiteral("meanLowBandEnergy")).toDouble();
        }
        item.vocal = evidence.value(QStringLiteral("vocal")).toMap()
                         .value(QStringLiteral("state")).toString() == QLatin1String("Continuous Vocals");
        input.push_back(std::move(item));
    }

    const bool hasGrid = downbeats.size() >= 2;
    const auto parts = st::layoutPhrases(std::move(input), std::move(downbeats), durationSec);
    std::vector<TrackSegment> output;
    output.reserve(parts.size());
    for (const auto& part : parts) {
        // The merged part inherits the evidence of the original section it overlaps most.
        const TrackSegment* base = nullptr;
        double best = -1;
        for (const auto& section : sections) {
            const double overlap = std::min<double>(section.endTime, part.end) - std::max<double>(section.startTime, part.start);
            if (overlap > best) { best = overlap; base = &section; }
        }
        TrackSegment segment = base ? *base : TrackSegment{};
        segment.label = QString::fromStdString(part.label);
        const auto color = st::colorFor(part.label);
        segment.colorHex = QString::fromLatin1(color.data(), static_cast<qsizetype>(color.size()));
        segment.startTime = static_cast<float>(part.start);
        segment.endTime = static_cast<float>(part.end);
        segment.confidence = part.confidence;
        segment.phraseStarts = QVector<double>(part.innerStarts.begin(), part.innerStarts.end());
        if (base && segment.boundaryActivation >= 0) {
            // The activation belongs to the boundary at the start of the first source section.
            for (const auto& section : sections)
                if (std::abs(section.startTime - part.start) < 2.0) { segment.boundaryActivation = section.boundaryActivation; break; }
        }
        if (part.hasEnergy) {
            segment.structureEvidence.insert(QStringLiteral("meanRms"), part.rms);
            segment.structureEvidence.insert(QStringLiteral("meanLowBandEnergy"), part.low);
            if (vocalsFor)
                segment.structureEvidence.insert(QStringLiteral("vocal"), vocalsFor(part.start, part.end));
        }
        QVariantList sourceLabels;
        for (const auto& label : part.sourceLabels) sourceLabels.append(QString::fromStdString(label));
        segment.structureEvidence.insert(QStringLiteral("layout"), QVariantMap{
            {QStringLiteral("sources"), part.sources},
            {QStringLiteral("detectorLabels"), sourceLabels},
            {QStringLiteral("snappedToBars"), hasGrid}
        });
        output.push_back(std::move(segment));
    }
    return output;
}

} // namespace analysis
