#include "analysis/internal/StructureFusion.h"

#include <algorithm>
#include <cmath>
#include <numeric>

namespace analysis {
namespace {

using namespace linkseg;

struct Texture {
    std::array<double, 12> chroma {};
    double rms = 0;
    double onset = 0;
    double low = 0;
};

Texture describe(const Section& section, const AnalysisFeatures& features)
{
    Texture result;
    const auto first = features.secondsToFrame(section.start);
    const auto last = features.secondsToFrame(section.end);
    const auto average = [first, last](const auto& values) {
        const auto limit = std::min(values.size(), last);
        return limit > first
            ? std::accumulate(values.begin() + first, values.begin() + limit, 0.0) / (limit - first) : 0.0;
    };
    result.rms = average(features.rms);
    result.onset = average(features.onsetStrength);
    result.low = average(features.lowEnergy);
    const auto harmonic = std::ranges::lower_bound(features.harmony, section.start, {},
                                                  &AnalysisFeatures::HarmonicFrame::timeSec);
    for (auto it = harmonic; it != features.harmony.end() && it->timeSec < section.end; ++it)
        for (std::size_t pitch = 0; pitch < result.chroma.size(); ++pitch)
            result.chroma[pitch] += it->pitchClasses[pitch];
    return result;
}

bool similarTexture(const Texture& a, const Texture& b)
{
    const auto dot = [](const auto& x, const auto& y) {
        return std::inner_product(x.begin(), x.end(), y.begin(), 0.0);
    };
    const double norm = std::sqrt(dot(a.chroma, a.chroma) * dot(b.chroma, b.chroma));
    const auto comparable = [](double x, double y) { return std::min(x, y) >= .5 * std::max(x, y); };
    return norm > 1e-8 && dot(a.chroma, b.chroma) >= .83 * norm
        && comparable(a.rms, b.rms) && comparable(a.onset, b.onset) && comparable(a.low, b.low);
}

QString arrangement(const Section& section, std::span<const TrackSegment> dsp)
{
    double strongest = 0;
    QString function;
    for (const auto& part : dsp) {
        if (part.label != QLatin1String("Drop") && part.label != QLatin1String("Breakdown")
            && part.label != QLatin1String("Build"))
            continue;
        const double overlap = std::min<double>(section.end, part.endTime)
            - std::max<double>(section.start, part.startTime);
        if (overlap > strongest) {
            strongest = overlap;
            function = part.label == QLatin1String("Build") ? QStringLiteral("Buildup") : part.label;
        }
    }
    return strongest >= .65 * (section.end - section.start) ? function : QString{};
}

} // namespace

void addVocalPhrases(TrackSegment& section, std::span<const BeatMarker> grid,
                     const vocal::Timeline& vocals)
{
    if (vocals.frames.empty() || section.label == QLatin1String("Silence")) return;
    const auto first = std::ranges::lower_bound(grid, section.startTime, {}, &BeatMarker::positionSec);
    const auto last = std::ranges::upper_bound(first, grid.end(), section.endTime, {}, &BeatMarker::positionSec);
    if (last - first < 17) return;
    QVariantList decisions;
    auto& starts = section.phraseStarts;
    for (auto it = first + 8; it + 8 < last; ++it) {
        if (!it->isBeat || !it->isDownbeat || !it[-8].isDownbeat || !it[8].isDownbeat) continue;
        const double left = it[-8].positionSec, at = it->positionSec, right = it[8].positionSec;
        const auto next = std::lower_bound(starts.begin(), starts.end(), at);
        if ((next != starts.end() && *next < right)
            || (next != starts.begin() && *std::prev(next) > left)) continue;
        const auto before = vocals.summarize(left, at);
        const auto after = vocals.summarize(at, right);
        using vocal::State;
        const bool entry = before.state == State::Instrumental && after.state == State::Continuous;
        const bool exit = before.state == State::Continuous && after.state == State::Instrumental;
        if (!entry && !exit) continue;
        // A singer starting midway through the next bar should not move an
        // earlier boundary. Check the beat on each side of the proposed cut.
        const auto nearVoice = entry ? vocals.summarize(at, it[1].positionSec)
                                     : vocals.summarize(it[-1].positionSec, at);
        if (nearVoice.observedCoverage < .95 || nearVoice.vocalCoverage < .5) continue;
        starts.insert(next, at);
        decisions.append(QVariantMap{{"time", at}, {"event", entry ? "entry" : "exit"},
            {"before", before.vocalCoverage}, {"after", after.vocalCoverage}});
    }
    if (!decisions.empty())
        section.structureEvidence.insert("vocalPhraseChanges", decisions);
}

QVariantMap vocalEvidence(const vocal::Summary& evidence)
{
    return {
        {QStringLiteral("state"), QString::fromLatin1(vocal::stateName(evidence.state))},
        {QStringLiteral("observedCoverage"), evidence.observedCoverage},
        {QStringLiteral("activeSeconds"), evidence.activeSeconds},
        {QStringLiteral("coverage"), evidence.vocalCoverage},
        {QStringLiteral("longestRunSeconds"), evidence.longestRunSeconds},
        {QStringLiteral("longestUninterruptedSeconds"), evidence.longestUninterruptedSeconds},
        {QStringLiteral("meanActiveShare"), evidence.meanActiveShare},
        {QStringLiteral("leakageCoverage"), evidence.leakageCoverage}
    };
}

std::vector<TrackSegment> fuseStructure(const linkseg::Result& network,
                                       const AnalysisFeatures& features,
                                       std::span<const TrackSegment> dsp,
                                       const vocal::Timeline& vocals)
{
    using namespace linkseg;
    std::vector<TrackSegment> output;
    std::vector<Texture> textures;
    std::vector<vocal::Summary> activity;
    for (const auto& section : network.sections) {
        textures.push_back(describe(section, features));
        activity.push_back(vocals.summarize(section.start, section.end));
    }
    constexpr std::array colors {"#6B7280", "#4A86C5", "#BB655A", "#5092AB", "#6477A5", "#77965E", "#9B78AC", "#687786"};
    const auto name = [](Label value) { return QString::fromLatin1(classNames[value]); };
    const auto sectionCount = network.sections.size();
    for (std::size_t i = 0; i < sectionCount; ++i) {
        const auto& original = network.sections[i];
        auto scores = original.meanSoftmax;
        Label final = original.label;
        auto reason = QStringLiteral("reference-majority-vote");
        int repetitionSection = -1;
        float repetitionVote = 0;
        const bool sustainedVocals = activity[i].state == vocal::State::Continuous;
        const bool vocalConflict = original.label == Instrumental && sustainedVocals;
        if (sustainedVocals) scores[Instrumental] *= .15f;
        if (vocalConflict) {
            final = Unknown;
            reason = QStringLiteral("sustained-vocals-conflict-lacks-supported-role");
            auto alternative = Verse;
            float next = 0;
            for (const auto candidate : {Verse, Chorus, Intro, Outro, Bridge}) {
                if (candidate == alternative) continue;
                if (scores[candidate] > scores[alternative]) {
                    next = scores[alternative];
                    alternative = candidate;
                } else {
                    next = std::max(next, scores[candidate]);
                }
            }
            if (network.repeatedRole.size() == sectionCount * sectionCount) {
                for (std::size_t j = 0; j < sectionCount; ++j) {
                    const auto& peer = network.sections[j];
                    const float support = network.repeatedRole[i * sectionCount + j];
                    if (peer.label == alternative && peer.voteShare[alternative] >= .6f
                        && activity[j].state == vocal::State::Continuous
                        && support >= .65f && support > repetitionVote && similarTexture(textures[i], textures[j])) {
                        repetitionSection = static_cast<int>(j);
                        repetitionVote = support;
                    }
                }
            }
            const bool clearAlternative = original.voteShare[alternative] >= .35f
                && scores[alternative] >= .25f && scores[alternative] - next >= .12f;
            const bool backedByRepetition = repetitionSection >= 0
                && original.voteShare[alternative] >= .22f
                && scores[alternative] >= .20f && scores[alternative] - next >= .06f;
            if (original.endRow - original.firstRow >= 4 && (clearAlternative || backedByRepetition)) {
                final = alternative;
                reason = clearAlternative ? QStringLiteral("sustained-vocals-and-clear-model-alternative")
                                          : QStringLiteral("sustained-vocals-and-similar-repeated-section");
            }
        }

        QVariantList candidates;
        for (int c = 0; c < classCount; ++c) {
            candidates.append(QVariantMap{
                {QStringLiteral("label"), name(static_cast<Label>(c))},
                {QStringLiteral("meanLogit"), original.meanLogits[c]},
                {QStringLiteral("voteShare"), original.voteShare[c]},
                {QStringLiteral("meanSoftmax"), original.meanSoftmax[c]},
                {QStringLiteral("fusionScore"), scores[c]}
            });
        }
        QVariantMap diagnostics {
            {QStringLiteral("originalLabel"), name(original.label)},
            {QStringLiteral("finalLabel"), name(final)},
            {QStringLiteral("reason"), reason},
            {QStringLiteral("firstModelRow"), original.firstRow},
            {QStringLiteral("endModelRow"), original.endRow},
            {QStringLiteral("instrumentalMultiplier"), sustainedVocals ? .15 : 1.0},
            {QStringLiteral("confidenceStatus"), QStringLiteral("uncalibrated")},
            {QStringLiteral("candidates"), candidates}
        };
        if (final != Unknown)
            diagnostics.insert(QStringLiteral("finalModelVoteShare"), original.voteShare[final]);
        if (repetitionSection >= 0) {
            diagnostics.insert(QStringLiteral("repeatedSectionIndex"), repetitionSection);
            diagnostics.insert(QStringLiteral("sameRoleLinkVoteShare"), repetitionVote);
        }
        auto voice = vocalEvidence(activity[i]);
        voice.insert(QStringLiteral("source"), QString::fromLatin1(vocals.source));
        TrackSegment section;
        section.startTime = static_cast<float>(original.start);
        section.endTime = static_cast<float>(original.end);
        section.label = name(final);
        section.colorHex = QString::fromLatin1(colors[final]);
        section.analysisSource = QString::fromLatin1(modelId) + QStringLiteral("+vocal2+phrase-vocal1");
        section.boundaryActivation = original.boundaryActivation;
        section.structureEvidence = {
            {QStringLiteral("arrangementFunction"), arrangement(original, dsp)},
            {QStringLiteral("vocal"), voice},
            {QStringLiteral("meanRms"), textures[i].rms},
            {QStringLiteral("meanOnsetStrength"), textures[i].onset},
            {QStringLiteral("meanLowBandEnergy"), textures[i].low},
            {QStringLiteral("classification"), diagnostics}
        };
        output.push_back(std::move(section));
    }
    return output;
}

} // namespace analysis
