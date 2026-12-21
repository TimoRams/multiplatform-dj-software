#include "TrackData.h"
#include "waveform/WaveformVisualStyle.h"
#include "domain/BeatGridTiming.h"
#include "analysis/AnalysisTypes.h"
#include "waveform/WaveformLineBuilder.h"

#include <QMetaObject>
#include <QThread>
#include <algorithm>
#include <array>
#include <cmath>

namespace {

constexpr int kNormalizationRangeBins = 128;
constexpr int kPeakFramesPerCanonicalLine = TrackData::PEAK_POINTS_PER_SECOND
    / static_cast<int>(WaveformLineStore::kCanonicalLinesPerSecond);
static_assert(kPeakFramesPerCanonicalLine > 0);

// Amplitude comes exclusively from the band envelope, never from the peak
// mipmap. The two are normalised on completely different scales — the
// envelope by a per-band robust percentile, the peak mip by the global
// maximum sample — so mixing them meant the waveform visibly grew taller the
// moment the peak mip landed at the end of analysis. That end-of-analysis
// rebuild was the "everything suddenly stretches" artefact. Using one
// definition throughout keeps the geometry a track is first drawn with
// identical to the one it keeps forever. It also removes an existing
// inconsistency: peak mips are only produced for tracks up to ten minutes, so
// longer tracks never had the second pass and already looked like this.
WaveformLine makeCanonicalWaveformLine(const TrackData::WaveformBin& geometry,
                                      const TrackData::SpectralWaveformPoint& spectral,
                                      WaveformNormalizationState normalizationState)
{
    return waveform::makeCanonicalLine(geometry, spectral, normalizationState);
}

} // namespace

TrackData::TrackData(QObject* parent)
    : QObject(parent)
    , m_totalExpected(0)
    , m_globalMaxPeak(0.001f)
    , m_bpm(0.0)
    , m_firstBeatSample(0)
    , m_sampleRate(44100.0)
    , m_isBpmAnalyzed(false)
    , m_isKeyAnalyzed(false)
{
}

void TrackData::assertOwnerThread() const
{
    Q_ASSERT_X(QThread::currentThread() == thread(), "TrackData",
               "TrackData mutations are restricted to the QObject owner thread");
}

void TrackData::setAnalysisProvenance(const analysis::AnalysisSectionVersions& sections,
                                    const QString& beatFingerprint, const QString& keyFingerprint)
{
    assertOwnerThread();
    QMutexLocker locker(&m_mutex);
    const auto current = analysis::AnalysisSectionVersions::current();
    m_beatAnalysisVersion = sections.beatGrid ? sections.beatGrid : current.beatGrid;
    m_keyAnalysisVersion = sections.key ? sections.key : current.key;
    m_phraseAnalysisVersion = sections.phrase ? sections.phrase : 1;
    m_beatFingerprint = beatFingerprint;
    m_keyFingerprint = keyFingerprint;
}

analysis::AnalysisResult TrackData::createAnalysisSeed() const
{
    Q_ASSERT(QThread::currentThread() == thread());
    QMutexLocker locker(&m_mutex);
    analysis::AnalysisResult seed;
    seed.totalExpected = m_totalExpected;
    seed.globalMaxPeak = m_globalMaxPeak;
    seed.waveform = m_waveformSnapshot ? m_waveformSnapshot
        : std::make_shared<const QVector<WaveformBin>>(m_data);
    seed.spectralWaveform = m_rgbSnapshot ? m_rgbSnapshot
        : std::make_shared<const QVector<RgbWaveformFrame>>(m_rgbData);
    seed.overviewWaveform = m_overviewSnapshot ? m_overviewSnapshot
        : std::make_shared<const QVector<RgbWaveformFrame>>(m_overviewRgb);
    seed.peakMip = m_peakMipSnapshot ? m_peakMipSnapshot
        : std::make_shared<const QVector<PeakFrame>>(m_peakMip);
    seed.preparedWaveformLines = m_preparedWaveformLines;
    seed.bpm = m_bpm;
    seed.firstBeatSample = m_firstBeatSample;
    seed.sampleRate = m_sampleRate;
    seed.confidence = m_confidence;
    seed.beatGrid = m_beatGridInfo;
    seed.beatGridEditRevision = m_beatGridEditRevision;
    seed.beats = m_beatGrid;
    seed.phrases = m_segments;
    seed.detectedKey = m_detectedKey;
    seed.keyEvidence = m_keyEvidence;
    seed.sections.beatGrid = m_beatAnalysisVersion;
    seed.sections.key = m_keyAnalysisVersion;
    seed.sections.phrase = m_phraseAnalysisVersion;
    seed.beatFingerprint = m_beatFingerprint;
    seed.keyFingerprint = m_keyFingerprint;
    return seed;
}

bool TrackData::analysisPhrasesMatchGrid(const analysis::AnalysisResult& result) const
{
    QMutexLocker locker(&m_mutex);
    if (m_segmentOrigin != SegmentOrigin::Local)
        return false;
    const bool protectedGrid = m_beatGridInfo.protectedFromAnalysis()
        || (result.beatGridEditRevision && *result.beatGridEditRevision != m_beatGridEditRevision);
    return !protectedGrid
        || std::ranges::equal(m_beatGrid, result.beats, [](const BeatMarker& a, const BeatMarker& b) {
            return a.positionSec == b.positionSec && a.isDownbeat == b.isDownbeat
                && a.beatInBar == b.beatInBar;
        });
}

bool TrackData::applyAnalysisResult(const analysis::AnalysisResult& result, bool waveformOnly)
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (!result.validated || !result.complete || !result.error.isEmpty())
        return false;
    const bool matchingPhraseGrid = !waveformOnly && analysisPhrasesMatchGrid(result);
    {
        QMutexLocker locker(&m_mutex);
        m_totalExpected = result.totalExpected;
        m_globalMaxPeak = result.globalMaxPeak;
        m_waveformSnapshot = result.waveform;
        m_rgbSnapshot = result.spectralWaveform;
        m_overviewSnapshot = result.overviewWaveform;
        m_peakMipSnapshot = result.peakMip;
        if (result.preparedWaveformLines
            && installPreparedWaveformLinesLocked(
                result.preparedWaveformLines,
                result.identity.trackGeneration)) {
            m_waveformSnapshot.reset();
            m_rgbSnapshot.reset();
        } else {
            rebuildWaveformLineStoreLocked(result.identity.trackGeneration);
        }
        m_data.clear(); m_rgbData.clear(); m_overviewRgb.clear(); m_peakMip.clear();
        m_progressiveRgbReady.clear();
        m_progressiveNormalizationStates.clear();
        m_progressiveDirtyLineChunks.clear();
        m_progressivePendingLineChunks.clear();
        const bool protectedGrid = waveformOnly || m_beatGridInfo.protectedFromAnalysis()
            || (result.beatGridEditRevision && *result.beatGridEditRevision != m_beatGridEditRevision);
        if (matchingPhraseGrid && !result.phrases.empty()) {
            m_segments = result.phrases;
            m_phraseAnalysisVersion = result.sections.phrase;
        }
        if (!protectedGrid) {
            m_sampleRate = result.sampleRate;
            m_bpm = result.bpm;
            m_firstBeatSample = result.firstBeatSample;
            m_isBpmAnalyzed = result.bpm > 0.0;
            m_confidence = result.confidence;
            m_beatGridInfo = result.beatGrid;
            m_beatGrid = result.beats;
            m_beatGridSnapshot.reset();
            m_beatAnalysisVersion = result.sections.beatGrid;
            m_beatFingerprint = result.beatFingerprint;
        }
        if (!waveformOnly && !result.detectedKey.isEmpty()) {
            m_detectedKey = result.detectedKey;
            m_keyEvidence = result.keyEvidence;
            m_keyAnalysisVersion = result.sections.key;
            m_keyFingerprint = result.keyFingerprint;
        }
        m_isKeyAnalyzed = !m_detectedKey.isEmpty();
    }
    emit dataUpdated();
    emit rgbWaveformUpdated();
    emit overviewRgbUpdated();
    emit peakMipUpdated();
    if (waveformOnly)
        return true;
    emit bpmAnalyzed();
    emit beatgridChanged();
    emit segmentsAnalyzed();
    emit keyAnalyzed();
    return true;
}

void TrackData::rebuildWaveformLineStoreLocked(std::uint64_t trackGeneration)
{
    m_preparedWaveformLines.reset();
    const auto geometry = m_waveformSnapshot ? m_waveformSnapshot
        : std::make_shared<const QVector<WaveformBin>>(m_data);
    const auto spectral = m_rgbSnapshot ? m_rgbSnapshot
        : std::make_shared<const QVector<RgbWaveformFrame>>(m_rgbData);
    if (!geometry || geometry->isEmpty() || !spectral || spectral->isEmpty())
        return;

    // The render-store generation is intentionally monotonic even when a loader
    // generation is reused after cancellation.  A scene-graph snapshot must
    // never mistake a new timeline for an older immutable one.
    trackGeneration = std::max(trackGeneration, m_waveformLineGeneration + 1);
    m_waveformLineGeneration = trackGeneration;

    const int totalLines = geometry->size();
    m_waveformLineStore.reset(trackGeneration, static_cast<std::uint32_t>(totalLines));

    std::vector<WaveformLineChunk> publication;
    publication.reserve(static_cast<std::size_t>(
        (totalLines + static_cast<int>(WaveformLineStore::kChunkSize) - 1)
        / static_cast<int>(WaveformLineStore::kChunkSize)));
    for (int first = 0, chunkIndex = 0; first < totalLines;
         first += static_cast<int>(WaveformLineStore::kChunkSize), ++chunkIndex) {
        const int count = std::min(static_cast<int>(WaveformLineStore::kChunkSize), totalLines - first);
        auto lines = std::make_shared<std::vector<WaveformLine>>(static_cast<size_t>(count));
        for (int local = 0; local < count; ++local) {
            const auto lineIndex = static_cast<std::uint32_t>(first + local);
            (*lines)[static_cast<size_t>(local)] = makeCanonicalWaveformLine(
                (*geometry)[static_cast<int>(lineIndex)],
                waveform::interpolateSpectral(
                    *spectral, lineIndex, static_cast<std::uint32_t>(totalLines)),
                WaveformNormalizationState::Final);
        }
        publication.push_back({
            trackGeneration, static_cast<std::uint32_t>(chunkIndex), static_cast<std::uint32_t>(first),
            static_cast<std::uint32_t>(count), static_cast<std::uint32_t>(totalLines), std::move(lines)});
    }
    const auto published = m_waveformLineStore.publishBatch(
        std::move(publication));
    Q_ASSERT(published == WaveformLineStore::PublishResult::Accepted);
}

bool TrackData::installPreparedWaveformLinesLocked(
    const std::shared_ptr<const waveform::PreparedWaveformLines>& prepared,
    std::uint64_t trackGeneration)
{
    if (!prepared || prepared->totalLineCount == 0 || prepared->chunks.empty())
        return false;

    trackGeneration = std::max(trackGeneration, m_waveformLineGeneration + 1);
    if (!m_waveformLineStore.installPreparedFinal(
            trackGeneration, prepared->totalLineCount, prepared->chunks)) {
        return false;
    }
    m_waveformLineGeneration = trackGeneration;
    m_preparedWaveformLines = prepared;
    return true;
}

QVector<TrackData::RgbWaveformFrame> TrackData::downsampleOverview(
    const QVector<RgbWaveformFrame>& src, int maxBins)
{
    if (src.isEmpty() || maxBins <= 0)
        return {};
    const int total = src.size();
    const int factor = std::max(1, (total + maxBins - 1) / maxBins);
    QVector<RgbWaveformFrame> out;
    out.reserve((total + factor - 1) / factor);
    for (int i = 0; i < total; i += factor) {
        const int end = std::min(i + factor, total);
        RgbWaveformFrame bin;
        waveform_visual::BandPower power;
        for (int j = i; j < end; ++j) {
            const auto& f = src[j];
            bin.peak = std::max(bin.peak, f.peak);
            power.add({f.bass, f.mid, f.treble, f.rms});
        }
        const auto bands = power.amplitudes();
        bin.rms = bands.rms;
        bin.bass = bands.bass;
        bin.mid = bands.mid;
        bin.treble = bands.treble;
        out.push_back(bin);
    }
    return out;
}

void TrackData::setBpmData(double bpm, qint64 firstBeatSample, double sampleRate,
                           std::vector<BeatMarker> beatGrid)
{
    assertOwnerThread();
    setBpmData(bpm, firstBeatSample, sampleRate, std::move(beatGrid), ConfidenceInfo{}, BeatGridInfo{});
}

void TrackData::setBpmData(double bpm, qint64 firstBeatSample, double sampleRate,
                           std::vector<BeatMarker> beatGrid,
                           ConfidenceInfo confidence,
                           BeatGridInfo beatGridInfo,
                           bool allowLockedGridEdit)
{
    bool beatgridUpdated = false;
    {
        QMutexLocker locker(&m_mutex);
        // Background analysis must never replace a locked grid. An explicit,
        // validated USB BPM edit replaces it while retaining the lock.
        if (m_beatGridInfo.lockedByUser && !allowLockedGridEdit)
            return;
        m_bpm             = bpm;
        m_firstBeatSample = firstBeatSample;
        m_sampleRate      = sampleRate;
        m_isBpmAnalyzed   = (bpm > 0.0);
        m_confidence      = confidence;
        if (!beatGrid.empty()) {
            m_beatGrid = std::move(beatGrid);
            m_beatGridSnapshot.reset();
            beatgridUpdated = true;
        }
        if (beatGridInfo.type != BeatGridType::Unknown || !beatGridInfo.tempoNodes.empty()
            || beatGridInfo.userModified || beatGridInfo.lockedByUser) {
            m_beatGridInfo = std::move(beatGridInfo);
        }
    }
    emit bpmAnalyzed();
    if (beatgridUpdated)
        emit beatgridChanged();
}

double TrackData::bpmAt(double positionSec) const
{
    const auto grid = getBeatGridSnapshot();
    QMutexLocker locker(&m_mutex);
    if (m_beatGridInfo.type != BeatGridType::DynamicTempo || grid->size() < 2
        || !std::isfinite(positionSec))
        return m_bpm;
    return 60.0 / beatgrid::intervalAt(*grid, positionSec, m_bpm).duration;
}

void TrackData::ensureProvisionalBeatgrid(double trackLengthSec)
{
    assertOwnerThread();
    double bpm = 0.0;
    double sampleRate = 0.0;
    qint64 firstBeatSample = 0;
    float confidence = 0.35f;
    {
        QMutexLocker locker(&m_mutex);
        if (!m_beatGrid.empty() || m_bpm <= 0.0 || m_sampleRate <= 0.0
            || trackLengthSec <= 0.0) {
            return;
        }
        bpm = m_bpm;
        sampleRate = m_sampleRate;
        firstBeatSample = m_firstBeatSample;
        confidence = std::max(confidence, m_confidence.bpmConfidence);
    }

    const double beatDuration = 60.0 / bpm;
    const double anchor = static_cast<double>(firstBeatSample) / sampleRate;
    const int firstIndex = static_cast<int>(
        std::floor((-TransportLimits::kPreRollSeconds - anchor) / beatDuration));
    const int lastIndex = static_cast<int>(
        std::ceil((trackLengthSec - anchor) / beatDuration));
    std::vector<BeatMarker> grid;
    grid.reserve(static_cast<size_t>(std::max(0, lastIndex - firstIndex + 1)));
    for (int beatIndex = firstIndex; beatIndex <= lastIndex; ++beatIndex) {
        const double position = anchor + static_cast<double>(beatIndex) * beatDuration;
        if (position < -TransportLimits::kPreRollSeconds - 0.001
            || position > trackLengthSec + 0.001) {
            continue;
        }
        const int beatInBarZeroBased = ((beatIndex % 4) + 4) % 4;
        BeatMarker marker;
        marker.positionSec = position;
        marker.isDownbeat = beatInBarZeroBased == 0;
        marker.barIndex = static_cast<int>(
            std::floor(static_cast<double>(beatIndex) / 4.0));
        marker.barNumber = marker.barIndex + 1;
        marker.beatInBar = beatInBarZeroBased + 1;
        marker.confidence = confidence;
        grid.push_back(marker);
    }

    {
        QMutexLocker locker(&m_mutex);
        if (!m_beatGrid.empty() || std::abs(m_bpm - bpm) > 1.0e-9)
            return;
        m_beatGrid = std::move(grid);
        m_beatGridSnapshot.reset();
        m_beatGridInfo.type = BeatGridType::ConstantTempo;
        m_beatGridInfo.tempoNodes = {{anchor, bpm, confidence}};
        m_beatGridInfo.userModified = false;
        m_beatGridInfo.lockedByUser = false;
    }
    emit beatgridChanged();
}

void TrackData::shiftBeatgridToDownbeat(double newAnchorSec, double trackLengthSec)
{
    assertOwnerThread();
    if (!std::isfinite(newAnchorSec) || trackLengthSec <= 0.0)
        return;
    bool shiftedDynamic = false;
    {
        QMutexLocker locker(&m_mutex);
        if (m_beatGridInfo.type == BeatGridType::DynamicTempo && !m_beatGrid.empty()) {
            const auto nearest = std::min_element(m_beatGrid.begin(), m_beatGrid.end(),
                [newAnchorSec](const auto& a, const auto& b) {
                    return std::abs(a.positionSec - newAnchorSec)
                        < std::abs(b.positionSec - newAnchorSec);
                });
            const auto anchorIndex = nearest - m_beatGrid.begin();
            const double delta = newAnchorSec - nearest->positionSec;
            for (std::size_t i = 0; i < m_beatGrid.size(); ++i) {
                auto& marker = m_beatGrid[i];
                const auto index = static_cast<std::ptrdiff_t>(i) - anchorIndex;
                marker.positionSec += delta;
                marker.beatInBar = static_cast<int>((index % 4 + 4) % 4) + 1;
                marker.isDownbeat = marker.beatInBar == 1;
                marker.barIndex = static_cast<int>(std::floor(static_cast<double>(index) / 4.0));
                marker.barNumber = marker.barIndex + 1;
                marker.userModified = true;
                marker.lockedByUser = true;
            }
            for (auto& node : m_beatGridInfo.tempoNodes)
                node.positionSec += delta;
            m_firstBeatSample = static_cast<qint64>(std::llround(newAnchorSec * m_sampleRate));
            m_beatGridInfo.userModified = true;
            m_beatGridInfo.lockedByUser = true;
            m_beatGridSnapshot.reset();
            alignSegmentsToBeatgridLocked();
            shiftedDynamic = true;
        }
    }
    if (shiftedDynamic) {
        emit beatgridChanged();
        emit segmentsAnalyzed();
        return;
    }
    double bpm;
    {
        QMutexLocker locker(&m_mutex);
        bpm = m_bpm;
    }
    if (bpm <= 0.0 || trackLengthSec <= 0.0) return;

    const double beatDur = 60.0 / bpm;
    std::vector<BeatMarker> grid;
    grid.reserve(static_cast<size_t>(trackLengthSec / beatDur) + 4);

    const double preRollSec = TransportLimits::kPreRollSeconds;
    for (int i = -1; ; --i) {
        double pos = newAnchorSec + i * beatDur;
        if (pos < -(preRollSec + beatDur * 0.5)) break;
        if (pos < -preRollSec) pos = -preRollSec;
        BeatMarker marker;
        marker.positionSec = pos;
        marker.barIndex = i / 4;
        marker.barNumber = marker.barIndex + 1;
        marker.confidence = 1.0f;
        marker.userModified = true;
        marker.lockedByUser = true;
        grid.push_back(marker);
        if (pos <= -preRollSec) break;
    }

    for (int i = 0; ; ++i) {
        double pos = newAnchorSec + i * beatDur;
        if (pos > trackLengthSec + beatDur * 0.5) break;
        if (pos > trackLengthSec) pos = trackLengthSec;
        BeatMarker marker;
        marker.positionSec = pos;
        marker.barIndex = i / 4;
        marker.barNumber = marker.barIndex + 1;
        marker.confidence = 1.0f;
        marker.userModified = true;
        marker.lockedByUser = true;
        grid.push_back(marker);
        if (pos >= trackLengthSec) break;
    }

    std::sort(grid.begin(), grid.end(),
        [](const BeatMarker& a, const BeatMarker& b){
            return a.positionSec < b.positionSec;
        });
    grid.erase(std::unique(grid.begin(), grid.end(),
        [](const BeatMarker& a, const BeatMarker& b){
            return std::abs(a.positionSec - b.positionSec) < 0.001;
        }), grid.end());

    for (int k = 0; k < static_cast<int>(grid.size()); ++k) {
        const int beatIdx = static_cast<int>(
            std::llround((grid[k].positionSec - newAnchorSec) / beatDur));
        const int mod4 = ((beatIdx % 4) + 4) % 4;
        grid[k].isDownbeat = (mod4 == 0);
        grid[k].barIndex = static_cast<int>(
            std::floor(static_cast<double>(beatIdx) / 4.0));
        grid[k].barNumber = grid[k].barIndex + 1;
        grid[k].beatInBar = mod4 + 1;
        grid[k].confidence = 1.0f;
        grid[k].userModified = true;
        grid[k].lockedByUser = true;
    }

    {
        QMutexLocker locker(&m_mutex);
        m_firstBeatSample = static_cast<qint64>(std::llround(newAnchorSec * m_sampleRate));
        m_beatGrid = std::move(grid);
        m_beatGridSnapshot.reset();
        m_beatGridInfo.type = BeatGridType::ConstantTempo;
        m_beatGridInfo.userModified = true;
        m_beatGridInfo.lockedByUser = true;
        alignSegmentsToBeatgridLocked();
    }
    emit beatgridChanged();
    emit segmentsAnalyzed();
}

void TrackData::nudgeBeatgrid(double deltaSec, double trackLengthSec)
{
    assertOwnerThread();
    if (std::abs(deltaSec) < 1e-9 || trackLengthSec <= 0.0)
        return;

    {
        QMutexLocker locker(&m_mutex);
        if (m_beatGrid.empty())
            return;

        const double preRollSec = TransportLimits::kPreRollSeconds;
        for (auto& marker : m_beatGrid) {
            marker.positionSec = std::clamp(marker.positionSec + deltaSec,
                                            -(preRollSec + 0.001),
                                            trackLengthSec + 0.001);
            marker.userModified = true;
            marker.lockedByUser = true;
        }

        std::sort(m_beatGrid.begin(), m_beatGrid.end(),
                  [](const BeatMarker& a, const BeatMarker& b) {
                      return a.positionSec < b.positionSec;
                  });
        m_beatGrid.erase(std::unique(m_beatGrid.begin(), m_beatGrid.end(),
            [](const auto& a, const auto& b) {
                return std::abs(a.positionSec - b.positionSec) < 1.0e-9;
            }), m_beatGrid.end());
        m_beatGridSnapshot.reset();
        for (auto& node : m_beatGridInfo.tempoNodes)
            node.positionSec += deltaSec;

        m_firstBeatSample += static_cast<qint64>(std::llround(deltaSec * m_sampleRate));
        m_beatGridInfo.userModified = true;
        m_beatGridInfo.lockedByUser = true;
        alignSegmentsToBeatgridLocked();
    }
    emit beatgridChanged();
    emit segmentsAnalyzed();
}

bool TrackData::scaleDynamicBeatgrid(double factor)
{
    assertOwnerThread();
    if (factor != 2.0 && factor != 0.5)
        return false;
    {
        QMutexLocker locker(&m_mutex);
        if (m_beatGridInfo.type != BeatGridType::DynamicTempo || m_beatGrid.size() < 2)
            return false;
        const double storedAnchor = static_cast<double>(m_firstBeatSample) / m_sampleRate;
        const auto anchorBeat = std::min_element(m_beatGrid.begin(), m_beatGrid.end(),
            [storedAnchor](const auto& a, const auto& b) {
                return std::abs(a.positionSec - storedAnchor)
                    < std::abs(b.positionSec - storedAnchor);
            });
        const auto anchorIndex = static_cast<std::size_t>(anchorBeat - m_beatGrid.begin());
        const double anchor = m_beatGrid[anchorIndex].positionSec;
        std::vector<BeatMarker> grid;
        grid.reserve(factor == 2.0 ? m_beatGrid.size() * 2 : (m_beatGrid.size() + 1) / 2);
        for (std::size_t i = 0; i < m_beatGrid.size(); ++i) {
            if (factor == 0.5 && i % 2 != anchorIndex % 2)
                continue;
            grid.push_back(m_beatGrid[i]);
            if (factor == 2.0 && i + 1 < m_beatGrid.size()) {
                auto midpoint = m_beatGrid[i];
                midpoint.positionSec = (midpoint.positionSec + m_beatGrid[i + 1].positionSec) * 0.5;
                grid.push_back(midpoint);
            }
        }
        if (grid.size() < 2)
            return false;
        const auto newAnchor = std::lower_bound(grid.begin(), grid.end(), anchor,
            [](const auto& beat, double seconds) { return beat.positionSec < seconds; });
        const auto newAnchorIndex = newAnchor - grid.begin();
        for (std::size_t i = 0; i < grid.size(); ++i) {
            auto& marker = grid[i];
            const auto index = static_cast<std::ptrdiff_t>(i) - newAnchorIndex;
            marker.beatInBar = static_cast<int>((index % 4 + 4) % 4) + 1;
            marker.isDownbeat = marker.beatInBar == 1;
            marker.barIndex = static_cast<int>(std::floor(static_cast<double>(index) / 4.0));
            marker.barNumber = marker.barIndex + 1;
            marker.userModified = true;
            marker.lockedByUser = true;
        }
        m_bpm *= factor;
        for (auto& node : m_beatGridInfo.tempoNodes)
            node.bpm *= factor;
        m_firstBeatSample = static_cast<qint64>(std::llround(anchor * m_sampleRate));
        m_beatGrid = std::move(grid);
        m_beatGridInfo.userModified = true;
        m_beatGridInfo.lockedByUser = true;
        m_beatGridSnapshot.reset();
        alignSegmentsToBeatgridLocked();
    }
    emit bpmAnalyzed();
    emit beatgridChanged();
    emit segmentsAnalyzed();
    return true;
}

void TrackData::setBeatgridLocked(bool locked)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        if (m_beatGridInfo.lockedByUser != locked) ++m_beatGridEditRevision;
        m_beatGridInfo.lockedByUser = locked;
        for (auto& marker : m_beatGrid)
            marker.lockedByUser = locked;
        m_beatGridSnapshot.reset();
    }
    emit beatgridChanged();
}

void TrackData::setBpm(double bpm)
{
    assertOwnerThread();
    bool changed = false;
    bool gridChanged = false;
    {
        QMutexLocker locker(&m_mutex);
        if (m_bpm != bpm) {
            ++m_beatGridEditRevision;
            if (m_beatGridInfo.type == BeatGridType::DynamicTempo
                && !m_beatGrid.empty() && m_bpm > 0.0 && std::isfinite(bpm) && bpm > 0.0) {
                const double anchor = static_cast<double>(m_firstBeatSample) / m_sampleRate;
                const double ratio = m_bpm / bpm;
                for (auto& marker : m_beatGrid)
                    marker.positionSec = anchor + (marker.positionSec - anchor) * ratio;
                for (auto& node : m_beatGridInfo.tempoNodes) {
                    node.positionSec = anchor + (node.positionSec - anchor) * ratio;
                    node.bpm /= ratio;
                }
                m_beatGridSnapshot.reset();
                gridChanged = true;
            }
            m_bpm = bpm;
            // Manual tempo entry can provide the first BPM for an unanalysed track.
            m_isBpmAnalyzed = std::isfinite(bpm) && bpm > 0.0;
            changed = true;
        }
    }
    if (changed)
        emit bpmAnalyzed();
    if (gridChanged)
        emit beatgridChanged();
}

void TrackData::setKeyData(const QString& camelotKey, QVariantMap evidence)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_detectedKey  = camelotKey;
        m_keyEvidence = std::move(evidence);
        m_isKeyAnalyzed = !camelotKey.isEmpty();
    }
    emit keyAnalyzed();
}

void TrackData::reportAnalysisProgress(double progress, bool active)
{
    assertOwnerThread();
    m_analysisProgress.store(std::clamp(progress, 0.0, 1.0), std::memory_order_relaxed);
    m_analyzing.store(active, std::memory_order_relaxed);

    const int pct = static_cast<int>(std::round(progress * 100.0));
    if (!active) {
        m_lastEmittedProgressPct.store(-1, std::memory_order_relaxed);
        QMetaObject::invokeMethod(this, "emitAnalysisProgress", Qt::QueuedConnection);
        return;
    }
    if (pct == m_lastEmittedProgressPct.exchange(pct, std::memory_order_relaxed))
        return;
    QMetaObject::invokeMethod(this, "emitAnalysisProgress", Qt::QueuedConnection);
}

void TrackData::setSegmentsData(std::vector<TrackSegment> segments, SegmentOrigin origin)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_segments = std::move(segments);
        m_segmentOrigin = origin;
        if (m_beatGridInfo.lockedByUser)
            alignSegmentsToBeatgridLocked();
    }
    emit segmentsAnalyzed();
}

void TrackData::clearWaveformData()
{
    assertOwnerThread();
    bool keepPreview = false;
    {
        QMutexLocker locker(&m_mutex);
        keepPreview = (m_overviewSnapshot && !m_overviewSnapshot->isEmpty())
            || !m_overviewRgb.isEmpty();
        m_data.clear();
        m_rgbData.clear();
        m_peakMip.clear();
        m_waveformSnapshot.reset();
        m_rgbSnapshot.reset();
        m_peakMipSnapshot.reset();
        m_preparedWaveformLines.reset();
        m_waveformLineStore.reset(++m_waveformLineGeneration, 0);
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
        m_progressiveRgbReady.clear();
        m_progressiveNormalizationStates.clear();
        m_progressiveDirtyLineChunks.clear();
        m_progressivePendingLineChunks.clear();
        if (!keepPreview)
            m_totalExpected = 0;
        m_globalMaxPeak = 0.001f;
    }
    if (keepPreview)
        emit overviewRgbUpdated();
    else
        emit dataCleared();
}

void TrackData::beginVisualTrackLoad(std::uint64_t trackGeneration)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_data.clear();
        m_rgbData.clear();
        m_overviewRgb.clear();
        m_peakMip.clear();
        m_waveformSnapshot.reset();
        m_rgbSnapshot.reset();
        m_overviewSnapshot.reset();
        m_peakMipSnapshot.reset();
        m_preparedWaveformLines.reset();
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
        m_progressiveRgbReady.clear();
        m_progressiveNormalizationStates.clear();
        m_progressiveDirtyLineChunks.clear();
        m_progressivePendingLineChunks.clear();
        m_totalExpected = 0;
        m_globalMaxPeak = 0.001f;

        // Loader generations and renderer generations share only the identity
        // boundary. Preserve monotonicity even if a direct/test caller supplies
        // an older loader generation.
        m_waveformLineGeneration = std::max(
            trackGeneration, m_waveformLineGeneration + 1);
        m_waveformLineStore.reset(m_waveformLineGeneration, 0);
    }
    emit dataCleared();
}

void TrackData::clear()
{
    assertOwnerThread();
    reportAnalysisProgress(0.0, false);
    {
        QMutexLocker locker(&m_mutex);
        m_data.clear();
        m_rgbData.clear();
        m_overviewRgb.clear();
        m_peakMip.clear();
        m_waveformSnapshot.reset();
        m_rgbSnapshot.reset();
        m_overviewSnapshot.reset();
        m_peakMipSnapshot.reset();
        m_preparedWaveformLines.reset();
        m_waveformLineStore.reset(++m_waveformLineGeneration, 0);
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
        m_progressiveRgbReady.clear();
        m_progressiveNormalizationStates.clear();
        m_progressiveDirtyLineChunks.clear();
        m_progressivePendingLineChunks.clear();
        m_totalExpected = 0;
        m_globalMaxPeak = 0.001f;
        m_bpm = 0.0;
        m_firstBeatSample = 0;
        m_isBpmAnalyzed = false;
        m_confidence = {};
        m_beatGridInfo = {};
        m_detectedKey.clear();
        m_keyEvidence.clear();
        m_beatFingerprint.clear(); m_keyFingerprint.clear();
        m_beatAnalysisVersion = 3; m_keyAnalysisVersion = 1; m_phraseAnalysisVersion = 1;
        m_isKeyAnalyzed = false;
        m_beatGrid.clear();
        m_beatGridSnapshot.reset();
        m_segments.clear();
        m_segmentOrigin = SegmentOrigin::Local;
    }
    emit dataCleared();
}

void TrackData::setPeakMipData(QVector<PeakFrame>&& data)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_peakMipSnapshot = std::make_shared<const QVector<PeakFrame>>(std::move(data));
        m_peakMip.clear();
        // No line-store rebuild here any more. The peak mip no longer feeds
        // canonical line amplitude, so rebuilding every chunk when it arrived
        // changed nothing visually — it only re-published the whole timeline
        // near the end of analysis, which is exactly what made the waveform
        // appear to stretch and stalled the UI on long tracks.
    }
    emit peakMipUpdated();
}

QVector<TrackData::PeakFrame> TrackData::getPeakMipSlice(int startIdx, int endIdx, int* outStartIdx) const
{
    QMutexLocker locker(&m_mutex);
    if (outStartIdx)
        *outStartIdx = 0;
    const auto* source = m_peakMipSnapshot ? m_peakMipSnapshot.get() : &m_peakMip;
    if (source->isEmpty())
        return {};
    const int lo = std::max(0, startIdx);
    const int hi = std::min(endIdx, static_cast<int>(source->size()));
    if (lo >= hi)
        return {};
    QVector<PeakFrame> slice;
    slice.reserve(hi - lo);
    for (int i = lo; i < hi; ++i)
        slice.push_back((*source)[i]);
    if (outStartIdx)
        *outStartIdx = lo;
    return slice;
}

void TrackData::setRgbWaveformData(QVector<RgbWaveformFrame>&& frames)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        auto overview = downsampleOverview(frames);
        m_rgbSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(std::move(frames));
        m_overviewSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(std::move(overview));
        m_rgbData.clear();
        m_overviewRgb.clear();
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
        m_progressiveRgbReady.clear();
        m_progressiveNormalizationStates.clear();
        m_progressiveDirtyLineChunks.clear();
        m_progressivePendingLineChunks.clear();
        rebuildWaveformLineStoreLocked();
    }
    emit rgbWaveformUpdated();
    emit overviewRgbUpdated();
}

void TrackData::installCachedWaveform(
    QVector<WaveformBin>&& waveform,
    float globalMaxPeak,
    QVector<RgbWaveformFrame>&& rgb,
    QVector<PeakFrame>&& peakMip,
    std::shared_ptr<const waveform::PreparedWaveformLines> preparedLines,
    QVector<RgbWaveformFrame>&& preparedOverview)
{
    assertOwnerThread();
    // Production cache loads prepare this on the loader thread. Keep a fallback
    // for direct/test callers, but never rescan a long cached timeline in the UI.
    if (preparedOverview.isEmpty())
        preparedOverview = downsampleOverview(rgb);
    {
        QMutexLocker locker(&m_mutex);
        m_totalExpected = waveform.size();
        m_globalMaxPeak = std::max(0.001f, globalMaxPeak);
        m_waveformSnapshot = std::make_shared<const QVector<WaveformBin>>(std::move(waveform));
        m_rgbSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(std::move(rgb));
        m_overviewSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(
            std::move(preparedOverview));
        m_peakMipSnapshot = std::make_shared<const QVector<PeakFrame>>(std::move(peakMip));
        m_data.clear();
        m_rgbData.clear();
        m_overviewRgb.clear();
        m_peakMip.clear();
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
        m_progressiveRgbReady.clear();
        m_progressiveNormalizationStates.clear();
        m_progressiveDirtyLineChunks.clear();
        if (installPreparedWaveformLinesLocked(preparedLines)) {
            m_waveformSnapshot.reset();
            m_rgbSnapshot.reset();
        } else {
            rebuildWaveformLineStoreLocked();
        }
    }
    emit dataUpdated();
    emit rgbWaveformUpdated();
    emit overviewRgbUpdated();
    emit peakMipUpdated();
}

void TrackData::initializeCachedWaveformLines(
    int totalLines,
    int linesPerSecond,
    QVector<RgbWaveformFrame>&& preparedOverview)
{
    assertOwnerThread();
    if (totalLines <= 0 || linesPerSecond <= 0)
        return;
    {
        QMutexLocker locker(&m_mutex);
        m_totalExpected = totalLines;
        m_data.clear();
        m_rgbData.clear();
        m_peakMip.clear();
        m_waveformSnapshot.reset();
        m_rgbSnapshot.reset();
        m_peakMipSnapshot.reset();
        m_preparedWaveformLines.reset();
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
        m_progressivePendingLineChunks.clear();
        m_progressiveDirtyLineChunks.clear();
        m_overviewSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(
            std::move(preparedOverview));
        m_overviewRgb.clear();
        m_waveformLineStore.reset(
            ++m_waveformLineGeneration,
            static_cast<std::uint32_t>(totalLines),
            static_cast<std::uint32_t>(linesPerSecond));
    }
    emit overviewRgbUpdated();
    emit dataUpdated();
}

void TrackData::publishWaveformOverview(
    int totalLines,
    int linesPerSecond,
    QVector<RgbWaveformFrame>&& overview)
{
    assertOwnerThread();
    if (totalLines <= 0 || linesPerSecond <= 0 || overview.isEmpty())
        return;
    {
        QMutexLocker locker(&m_mutex);
        m_totalExpected = totalLines;
        const auto snapshot = m_waveformLineStore.snapshot();
        if (!snapshot
            || snapshot->totalLineCount != static_cast<std::uint32_t>(totalLines)
            || snapshot->linesPerSecond != static_cast<std::uint32_t>(linesPerSecond)) {
            m_waveformLineStore.reset(
                ++m_waveformLineGeneration,
                static_cast<std::uint32_t>(totalLines),
                static_cast<std::uint32_t>(linesPerSecond));
            m_progressivePendingLineChunks.clear();
            m_progressiveDirtyLineChunks.clear();
        }
        m_overviewSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(
            std::move(overview));
        m_overviewRgb.clear();
    }
    emit overviewRgbUpdated();
    emit dataUpdated();
}

void TrackData::applyCachedWaveformLineChunk(
    int firstLine,
    int totalLines,
    int linesPerSecond,
    std::shared_ptr<const std::vector<WaveformLine>> lines)
{
    WaveformLineBatch batch;
    batch.push_back({firstLine, std::move(lines)});
    applyCachedWaveformLineBatch(totalLines, linesPerSecond, std::move(batch));
}

void TrackData::applyCachedWaveformLineBatch(
    int totalLines,
    int linesPerSecond,
    WaveformLineBatch chunks)
{
    assertOwnerThread();
    if (totalLines <= 0 || linesPerSecond <= 0 || chunks.empty())
        return;
    bool accepted = false;
    {
        QMutexLocker locker(&m_mutex);
        auto snapshot = m_waveformLineStore.snapshot();
        if (!snapshot || snapshot->totalLineCount != static_cast<std::uint32_t>(totalLines)
            || snapshot->linesPerSecond != static_cast<std::uint32_t>(linesPerSecond)) {
            m_totalExpected = totalLines;
            m_waveformLineStore.reset(
                ++m_waveformLineGeneration,
                static_cast<std::uint32_t>(totalLines),
                static_cast<std::uint32_t>(linesPerSecond));
            snapshot = m_waveformLineStore.snapshot();
        }
        const auto chunkSize = static_cast<int>(snapshot->chunkSize);
        if (chunkSize <= 0)
            return;

        // Validate the complete viewport batch before publishing its first
        // member. Readers hold the same TrackData mutex, so they can observe
        // either the old snapshot or the complete guarded window, never a
        // partially filled sequence of adjacent cache chunks.
        for (const auto& chunk : chunks) {
            if (chunk.firstLine < 0 || chunk.firstLine >= totalLines
                || chunk.firstLine % chunkSize != 0
                || !chunk.lines || chunk.lines->empty()
                || static_cast<int>(chunk.lines->size())
                    != std::min(chunkSize, totalLines - chunk.firstLine)) {
                return;
            }
        }
        std::vector<WaveformLineChunk> publication;
        publication.reserve(chunks.size());
        for (auto& chunk : chunks) {
            const auto count = static_cast<int>(chunk.lines->size());
            const auto chunkIndex = static_cast<std::uint32_t>(
                chunk.firstLine / chunkSize);
            publication.push_back({
                snapshot->trackGeneration,
                chunkIndex,
                static_cast<std::uint32_t>(chunk.firstLine),
                static_cast<std::uint32_t>(count),
                static_cast<std::uint32_t>(totalLines),
                std::move(chunk.lines)});
        }
        const auto published = m_waveformLineStore.publishBatch(
            std::move(publication));
        accepted = published != WaveformLineStore::PublishResult::Rejected;
    }
    if (accepted) {
        emit dataUpdated();
        scheduleRgbWaveformEmit();
    }
}

void TrackData::setOverviewRgbData(QVector<RgbWaveformFrame>&& data)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_overviewSnapshot = std::make_shared<const QVector<RgbWaveformFrame>>(std::move(data));
        m_overviewRgb.clear();
        m_progressiveOvr.clear();
        m_progressiveLastFrame = 0;
    }
    emit overviewRgbUpdated();
}

void TrackData::preallocateRgbWaveform(int numBins)
{
    assertOwnerThread();
    QMutexLocker locker(&m_mutex);
    m_rgbSnapshot.reset();
    m_rgbData.fill(RgbWaveformFrame{}, numBins);
    m_progressiveRgbReady.fill(0, numBins);
    m_progressiveDirtyLineChunks.clear();
}

void TrackData::writeRgbWaveformRange(int fromBin, const QVector<RgbWaveformFrame>& data)
{
    assertOwnerThread();
    if (data.isEmpty()) return;
    {
        QMutexLocker locker(&m_mutex);
        const int avail = m_rgbData.size() - fromBin;
        if (avail <= 0) return;
        const int n = std::min(static_cast<int>(data.size()), avail);
        for (int i = 0; i < n; ++i)
            m_rgbData[fromBin + i] = data[i];
        _updateProgressiveOvr(fromBin, fromBin + n);
    }
    scheduleRgbWaveformEmit();
}

void TrackData::appendRgbWaveformData(const QVector<RgbWaveformFrame>& frames)
{
    assertOwnerThread();
    if (frames.isEmpty())
        return;
    {
        QMutexLocker locker(&m_mutex);
        const int oldSize = m_rgbData.size();
        m_rgbData.append(frames);
        _updateProgressiveOvr(oldSize, m_rgbData.size());
    }
    scheduleRgbWaveformEmit();
}

QVector<TrackData::RgbWaveformFrame> TrackData::getProgressiveOvrData(int* outProcessed) const
{
    QMutexLocker locker(&m_mutex);
    if (outProcessed) *outProcessed = m_progressiveLastFrame;
    return m_progressiveOvr;
}

QVector<TrackData::RgbWaveformFrame> TrackData::getRgbWaveformSlice(
    int startIndex, int endIndex, int* outStartIndex) const
{
    QMutexLocker locker(&m_mutex);

    if (outStartIndex)
        *outStartIndex = 0;

    const auto* source = m_rgbSnapshot ? m_rgbSnapshot.get() : &m_rgbData;
    if (source->isEmpty())
        return {};

    const int lo = std::max(0, startIndex);
    const int hi = std::min(endIndex, static_cast<int>(source->size()));
    if (lo >= hi)
        return {};

    QVector<RgbWaveformFrame> slice;
    slice.reserve(hi - lo);
    for (int i = lo; i < hi; ++i)
        slice.push_back((*source)[i]);

    if (outStartIndex)
        *outStartIndex = lo;

    return slice;
}

int TrackData::fillRgbWaveformSlice(QVector<RgbWaveformFrame>& dst, int startIndex, int endIndex) const
{
    QMutexLocker locker(&m_mutex);
    dst.clear();
    const auto* source = m_rgbSnapshot ? m_rgbSnapshot.get() : &m_rgbData;
    if (source->isEmpty()) return 0;
    const int lo = std::max(0, startIndex);
    const int hi = std::min(endIndex, static_cast<int>(source->size()));
    if (lo >= hi) return lo;
    const int n = hi - lo;
    dst.resize(n);
    for (int i = 0; i < n; ++i)
        dst[i] = (*source)[lo + i];
    return lo;
}

int TrackData::fillPeakMipSlice(QVector<PeakFrame>& dst, int startIdx, int endIdx) const
{
    QMutexLocker locker(&m_mutex);
    dst.clear();
    const auto* source = m_peakMipSnapshot ? m_peakMipSnapshot.get() : &m_peakMip;
    if (source->isEmpty()) return 0;
    const int lo = std::max(0, startIdx);
    const int hi = std::min(endIdx, static_cast<int>(source->size()));
    if (lo >= hi) return lo;
    const int n = hi - lo;
    dst.resize(n);
    for (int i = 0; i < n; ++i)
        dst[i] = (*source)[lo + i];
    return lo;
}

void TrackData::appendData(const QVector<WaveformBin>& newData)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_waveformSnapshot.reset();
        m_data.append(newData);
    }
    emit dataUpdated();
}

void TrackData::applyProgressiveWaveformChunk(int firstBin, int totalBins,
                                              const QVector<WaveformBin>& waveform,
                                              int firstSpectralBin,
                                              int totalSpectralBins,
                                              const QVector<SpectralWaveformPoint>& spectral,
                                              bool publishLineStoreImmediately,
                                              WaveformNormalizationState normalizationState)
{
    assertOwnerThread();
    if (totalBins <= 0 || firstBin < 0 || waveform.isEmpty()
        || spectral.isEmpty() || firstSpectralBin < 0
        || totalSpectralBins <= 0)
        return;
    bool acceptedUpdate = false;
    {
        QMutexLocker locker(&m_mutex);
        const int totalLines = totalBins;
        const auto lineSnapshot = m_waveformLineStore.snapshot();
        if (m_totalExpected != totalBins || !lineSnapshot
            || lineSnapshot->totalLineCount != static_cast<std::uint32_t>(totalLines)) {
            m_totalExpected = totalBins;
            // Full duration-sized vectors used to be allocated and zeroed here
            // on the GUI thread. For long sets that meant millions of objects in
            // one frame. Progressive rendering now lives only in sparse line
            // chunks plus the fixed-size overview until the immutable final
            // analysis snapshot arrives from the worker.
            m_data.clear();
            m_rgbData.clear();
            m_progressiveRgbReady.clear();
            m_progressiveNormalizationStates.fill(
                static_cast<quint8>(WaveformNormalizationState::Preview),
                (totalBins + kNormalizationRangeBins - 1)
                    / kNormalizationRangeBins);
            m_progressiveDirtyLineChunks.clear();
            m_progressivePendingLineChunks.clear();
            m_waveformSnapshot.reset();
            m_rgbSnapshot.reset();
            m_preparedWaveformLines.reset();
            m_waveformLineStore.reset(++m_waveformLineGeneration,
                                      static_cast<std::uint32_t>(totalLines));
        }
        const int geometryCount = std::min(
            static_cast<int>(waveform.size()), totalBins - firstBin);
        if (geometryCount > 0) {
            const QVector<WaveformBin> boundedGeometry =
                geometryCount == waveform.size()
                ? waveform : waveform.mid(0, geometryCount);
            if (m_progressiveNormalizationStates.isEmpty()) {
                m_progressiveNormalizationStates.fill(
                    static_cast<quint8>(WaveformNormalizationState::Preview),
                    (totalBins + kNormalizationRangeBins - 1)
                        / kNormalizationRangeBins);
            }
            int local = 0;
            while (local < boundedGeometry.size()) {
                const int global = firstBin + local;
                const int range = global / kNormalizationRangeBins;
                const int rangeEnd = std::min(
                    firstBin + static_cast<int>(boundedGeometry.size()),
                    (range + 1) * kNormalizationRangeBins);
                const int count = rangeEnd - global;
                const bool alreadyFinal = range >= 0
                    && range < m_progressiveNormalizationStates.size()
                    && m_progressiveNormalizationStates[range]
                        == static_cast<quint8>(WaveformNormalizationState::Final);
                if (!(normalizationState == WaveformNormalizationState::Preview
                      && alreadyFinal)) {
                    const auto geometrySegment = boundedGeometry.mid(local, count);
                    const int spectralSize = static_cast<int>(spectral.size());
                    const int localSpectralBegin = std::clamp(
                        static_cast<int>(
                            (static_cast<int64_t>(local) * spectral.size())
                            / std::max(1, geometryCount)),
                        0, spectralSize - 1);
                    const int localSpectralEnd = std::clamp(
                        static_cast<int>(
                            (static_cast<int64_t>(local + count) * spectral.size()
                                + geometryCount - 1)
                            / std::max(1, geometryCount)),
                        localSpectralBegin + 1, spectralSize);
                    const auto spectralSegment = spectral.mid(
                        localSpectralBegin,
                        localSpectralEnd - localSpectralBegin);
                    stageProgressiveWaveformLinesLocked(
                        global, geometrySegment, spectralSegment,
                        normalizationState);
                    updateProgressiveOverviewFromChunkLocked(
                        firstSpectralBin, totalSpectralBins, spectral);
                    acceptedUpdate = true;
                    if (normalizationState == WaveformNormalizationState::Final
                        && range >= 0
                        && range < m_progressiveNormalizationStates.size()) {
                        m_progressiveNormalizationStates[range] =
                            static_cast<quint8>(WaveformNormalizationState::Final);
                    }
                }
                local += count;
            }
            if (acceptedUpdate && publishLineStoreImmediately)
                flushProgressiveWaveformLinesLocked();
        }
    }
    if (acceptedUpdate)
        emit dataUpdated();
    if (acceptedUpdate && !spectral.isEmpty())
        scheduleRgbWaveformEmit();
}

void TrackData::flushProgressiveWaveformLines()
{
    assertOwnerThread();
    QMutexLocker locker(&m_mutex);
    flushProgressiveWaveformLinesLocked();
}

void TrackData::flushProgressiveWaveformLinesLocked()
{
    if (m_progressivePendingLineChunks.isEmpty())
        return;

    auto pending = std::move(m_progressivePendingLineChunks);
    m_progressivePendingLineChunks.clear();
    m_progressiveDirtyLineChunks.clear();
    std::vector<WaveformLineChunk> publication;
    publication.reserve(static_cast<std::size_t>(pending.size()));
    for (auto it = pending.begin(); it != pending.end(); ++it) {
        const auto snapshot = m_waveformLineStore.snapshot();
        const std::uint32_t chunkIndex = it.key();
        const auto& lines = it.value();
        if (!snapshot || !snapshot->chunks || !lines
            || chunkIndex >= snapshot->chunks->size()) {
            continue;
        }
        const std::uint32_t first = chunkIndex * snapshot->chunkSize;
        const std::uint32_t count = std::min(snapshot->chunkSize,
                                             snapshot->totalLineCount - first);
        publication.push_back({
            snapshot->trackGeneration, chunkIndex, first, count,
            snapshot->totalLineCount, lines});
    }
    if (!publication.empty()) {
        const auto published = m_waveformLineStore.publishBatch(
            std::move(publication));
        Q_ASSERT(published != WaveformLineStore::PublishResult::Rejected);
    }
}

void TrackData::stageProgressiveWaveformLinesLocked(
    int firstBin, const QVector<WaveformBin>& geometry,
    const QVector<SpectralWaveformPoint>& spectral,
    WaveformNormalizationState normalizationState)
{
    if (geometry.isEmpty() || spectral.isEmpty())
        return;
    const auto snapshot = m_waveformLineStore.snapshot();
    if (!snapshot || !snapshot->chunks || snapshot->chunkSize == 0
        || snapshot->totalLineCount == 0) {
        return;
    }

    const int firstLine = firstBin;
    const int lastLine = std::min(static_cast<int>(snapshot->totalLineCount) - 1,
        firstBin + static_cast<int>(geometry.size()) - 1);
    const std::uint32_t firstChunk = static_cast<std::uint32_t>(firstLine)
        / snapshot->chunkSize;
    const std::uint32_t lastChunk = static_cast<std::uint32_t>(lastLine)
        / snapshot->chunkSize;

    for (std::uint32_t chunkIndex = firstChunk; chunkIndex <= lastChunk; ++chunkIndex) {
        auto lines = m_progressivePendingLineChunks.value(chunkIndex);
        const std::uint32_t chunkFirst = chunkIndex * snapshot->chunkSize;
        const std::uint32_t chunkCount = std::min(snapshot->chunkSize,
                                                  snapshot->totalLineCount - chunkFirst);
        if (!lines) {
            lines = std::make_shared<std::vector<WaveformLine>>(chunkCount);
            if (const auto previous = snapshot->chunkAt(chunkIndex);
                previous && previous->lines && previous->lines->size() == lines->size()) {
                *lines = *previous->lines;
            }
            m_progressivePendingLineChunks.insert(chunkIndex, lines);
        }

        const int begin = std::max(firstLine, static_cast<int>(chunkFirst));
        const int end = std::min(lastLine + 1, static_cast<int>(chunkFirst + chunkCount));
        for (int globalLine = begin; globalLine < end; ++globalLine) {
            const auto sourceLine = static_cast<std::uint32_t>(
                globalLine - firstLine);
            (*lines)[static_cast<size_t>(globalLine - static_cast<int>(chunkFirst))]
                = makeCanonicalWaveformLine(
                    geometry[static_cast<int>(sourceLine)],
                    waveform::interpolateSpectral(
                        spectral, sourceLine,
                        static_cast<std::uint32_t>(geometry.size())),
                                            normalizationState);
        }
    }
}

void TrackData::updateProgressiveOverviewFromChunkLocked(
    int firstBin, int totalBins, const QVector<RgbWaveformFrame>& rgb)
{
    if (totalBins <= 0 || rgb.isEmpty())
        return;
    if (m_progressiveOvr.size() != kProgressiveBins) {
        m_progressiveOvr.fill(RgbWaveformFrame{}, kProgressiveBins);
        m_progressiveLastFrame = 0;
    }
    for (int local = 0; local < rgb.size(); ++local) {
        const int global = firstBin + local;
        if (global < 0 || global >= totalBins)
            continue;
        const int bin = static_cast<int>(
            (static_cast<int64_t>(global) * kProgressiveBins) / totalBins);
        if (bin < 0 || bin >= kProgressiveBins)
            continue;
        auto& target = m_progressiveOvr[bin];
        const auto& frame = rgb[local];
        target.rms = std::max(target.rms, frame.rms);
        target.peak = std::max(target.peak, frame.peak);
        target.bass = std::max(target.bass, frame.bass);
        target.mid = std::max(target.mid, frame.mid);
        target.treble = std::max(target.treble, frame.treble);
    }
    m_progressiveLastFrame = std::max(m_progressiveLastFrame,
                                      std::min(totalBins,
                                               firstBin + static_cast<int>(rgb.size())));
}

void TrackData::replaceAllData(QVector<WaveformBin>&& finalData, float finalGlobalMaxPeak)
{
    assertOwnerThread();
    {
        QMutexLocker locker(&m_mutex);
        m_waveformSnapshot = std::make_shared<const QVector<WaveformBin>>(std::move(finalData));
        m_data.clear();
        m_globalMaxPeak = finalGlobalMaxPeak;
    }
    emit dataUpdated();
}

void TrackData::reserve(int size)
{
    assertOwnerThread();
    QMutexLocker locker(&m_mutex);
    m_data.reserve(size);
}

void TrackData::flushRgbWaveformEmit()
{
    constexpr qint64 kMinIntervalMs = 90;
    const qint64 since = m_rgbEmitClock.isValid()
        ? m_rgbEmitClock.elapsed() : kMinIntervalMs;

    if (since < kMinIntervalMs) {
        QTimer::singleShot(static_cast<int>(kMinIntervalMs - since), this,
                           [this]() { flushRgbWaveformEmit(); });
        return;
    }

    m_rgbEmitPending = false;
    m_rgbEmitClock.restart();
    emit rgbWaveformUpdated();
}

void TrackData::scheduleRgbWaveformEmit()
{
    if (QThread::currentThread() != thread()) {
        QMetaObject::invokeMethod(this, "scheduleRgbWaveformEmit", Qt::QueuedConnection);
        return;
    }
    if (m_rgbEmitPending)
        return;
    m_rgbEmitPending = true;
    QMetaObject::invokeMethod(this, "flushRgbWaveformEmit", Qt::QueuedConnection);
}

void TrackData::_updateProgressiveOvr(int from, int to)
{
    if (m_totalExpected <= 0 || to <= from) return;
    if (m_progressiveOvr.size() != kProgressiveBins) {
        m_progressiveOvr.fill(RgbWaveformFrame{}, kProgressiveBins);
        m_progressiveLastFrame = 0;
    }
    const int dataSize = static_cast<int>(m_rgbData.size());
    const int end = std::min(to, dataSize);
    for (int i = from; i < end; ++i) {
        const int bin = static_cast<int>(
            (static_cast<int64_t>(i) * kProgressiveBins) / m_totalExpected);
        if (bin < 0 || bin >= kProgressiveBins) continue;
        auto& b = m_progressiveOvr[bin];
        const auto& f = m_rgbData[i];
        if (f.rms    > b.rms)    b.rms    = f.rms;
        if (f.peak > b.peak) b.peak = f.peak;
        if (f.bass > b.bass) b.bass = f.bass;
        if (f.mid > b.mid) b.mid = f.mid;
        if (f.treble > b.treble) b.treble = f.treble;
    }
    m_progressiveLastFrame = end;
}

void TrackData::alignSegmentsToBeatgridLocked()
{
    if (m_segmentOrigin == SegmentOrigin::Rekordbox || m_segments.empty() || m_beatGrid.size() < 2)
        return;

    std::vector<double> anchors;
    anchors.reserve(m_beatGrid.size());
    for (const auto& marker : m_beatGrid) {
        if (marker.isDownbeat || marker.beatInBar == 1)
            anchors.push_back(marker.positionSec);
    }
    if (anchors.size() < 2) {
        anchors.clear();
        anchors.reserve(m_beatGrid.size());
        for (const auto& marker : m_beatGrid)
            anchors.push_back(marker.positionSec);
    }

    auto nearestAnchor = [&](float sec) -> float {
        const double value = static_cast<double>(sec);
        const auto it = std::lower_bound(anchors.begin(), anchors.end(), value);
        if (it == anchors.begin())
            return static_cast<float>(*it);
        if (it == anchors.end())
            return static_cast<float>(anchors.back());
        const auto prev = std::prev(it);
        return static_cast<float>((std::abs(*prev - value) <= std::abs(*it - value)) ? *prev : *it);
    };

    for (auto& segment : m_segments) {
        if (segment.analysisSource.startsWith(QLatin1String("linkseg-")))
            continue; // LinkSeg boundaries can be between beats.
        segment.startTime = nearestAnchor(segment.startTime);
        segment.endTime = std::max(segment.startTime, nearestAnchor(segment.endTime));
        segment.phraseStarts.removeIf([&](double start) {
            return start <= segment.startTime || start >= segment.endTime;
        });
    }

    m_segments.erase(std::remove_if(m_segments.begin(), m_segments.end(),
        [](const TrackSegment& segment) {
            return segment.endTime <= segment.startTime + 0.01f;
        }), m_segments.end());
}
