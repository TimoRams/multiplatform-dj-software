#pragma once

#include "TrackData.h"
#include "waveform/WaveformCache.h"
#include "audio/cache/AudioCacheTypes.h"
#include "library/devices/rekordbox/RekordboxTypes.h"
#include "waveform/WaveformTypes.h"

#include <QByteArray>
#include <QImage>
#include <QString>
#include <QVector>
#include <juce_audio_formats/juce_audio_formats.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>

enum class TrackLoadError {
    None,
    EmptyPath,
    FileNotFound,
    UnsupportedFormat,
    DecoderCreationFailed,
    Cancelled,
    Superseded,
    Shutdown
};

enum class TrackLoadState {
    Idle,
    Queued,
    Loading,
    Preparing,
    Ready,
    Failed,
    CancelRequested,
    Cancelled,
    ShuttingDown
};

struct TrackMetadataSnapshot {
    QString title;
    QString artist;
    QString album;
    QString genre;
    QString comment;
    QString key;
    QString year;
    QString trackNumber;
    double tagBpm = 0.0;
    double durationSec = 0.0;
    double sampleRate = 0.0;
    std::int64_t lengthInSamples = 0;
    unsigned int channelCount = 0;
    std::int64_t fileSize = 0;
};

struct ImportedCueSnapshot {
    int index = -1;
    double positionSec = 0.0;
    double loopEndSec = -1.0;
    QString label;
    QString color;
};

struct ImportedTrackAnalysisSnapshot {
    double bpm = 0.0;
    std::vector<TrackData::BeatMarker> beats;
    TrackData::BeatGridInfo beatGridInfo;
    QVector<ImportedCueSnapshot> hotCues;
    QVector<ImportedCueSnapshot> memoryCues;
    QVector<ImportedCueSnapshot> loops;
    QVector<TrackData::RgbWaveformFrame> overviewWaveform;
    rekordbox::WaveformDetail waveformDetail;
    std::vector<TrackSegment> phrases;

    [[nodiscard]] bool hasBeatgrid() const noexcept {
        return bpm > 0.0 && !beats.empty();
    }
};

struct ExternalTrackLoadSnapshot {
    QString usbEditSession;
    QString sourceId;
    QString sourceAwareId;
    QString artworkPath;
    QString usbPathRecovery;
    TrackMetadataSnapshot metadata;
    ImportedTrackAnalysisSnapshot analysis;
    bool readOnly = true;
};

struct TrackLoadResult {
    std::uint64_t generation = 0;
    QString canonicalPath;
    TrackMetadataSnapshot metadata;
    AudioCacheHandle cacheHandle;
    WaveformCache::Payload waveformCache;
    QVector<TrackData::RgbWaveformFrame> instantOverview;
    int instantOverviewExpected = 0;
    bool waveformCacheLoaded = false;
    bool waveformRenderCacheAvailable = false;
    bool waveformRenderCacheDeferred = false;
    int waveformRenderLinesPerSecond = 0;
    int waveformRenderTotalLines = 0;
    WaveformLineBatch importedWaveform;
    QByteArray coverBytes;
    QImage coverImage;
    double autoCueSec = -1.0;
    TrackLoadError error = TrackLoadError::None;
    QString errorMessage;
    std::optional<ExternalTrackLoadSnapshot> external;

    [[nodiscard]] bool succeeded() const noexcept { return error == TrackLoadError::None; }
};

struct TrackVisualResult {
    std::uint64_t generation = 0;
    QString canonicalPath;
    WaveformCache::Payload waveformCache;
    QVector<TrackData::RgbWaveformFrame> instantOverview;
    int instantOverviewExpected = 0;
    bool waveformCacheLoaded = false;
    bool waveformRenderCacheAvailable = false;
    bool waveformRenderCacheDeferred = false;
    int waveformRenderLinesPerSecond = 0;
    int waveformRenderTotalLines = 0;
    WaveformLineBatch importedWaveform;
    QByteArray coverBytes;
    QImage coverImage;
};

class DeckTrackLoader
{
public:
    using CompletionCallback = std::function<void(TrackLoadResult)>;
    using VisualCompletionCallback = std::function<void(TrackVisualResult)>;
    using RenderChunkCallback = std::function<void(
        std::uint64_t generation, int totalLines, int linesPerSecond,
        WaveformLineBatch chunks)>;
    DeckTrackLoader(AudioPageCache& audioPageCache, int waveformPointsPerSecond);
    ~DeckTrackLoader();

    DeckTrackLoader(const DeckTrackLoader&) = delete;
    DeckTrackLoader& operator=(const DeckTrackLoader&) = delete;

    std::uint64_t loadTrack(QString path, CompletionCallback completion,
                            RenderChunkCallback renderChunk = {},
                            VisualCompletionCallback visualCompletion = {});
    std::uint64_t loadExternalTrack(QString path, ExternalTrackLoadSnapshot external,
                                    CompletionCallback completion,
                                    RenderChunkCallback renderChunk = {},
                                    VisualCompletionCallback visualCompletion = {});
    void setAutoCueOptions(bool enabled, int thresholdDb) noexcept { m_autoCueEnabled.store(enabled); m_autoCueThresholdDb.store(thresholdDb); }
    void setWaveformSeekHint(double positionSec) noexcept;
    void setWaveformDemand(const waveform::WaveformDemand& demand) noexcept;
    void requestCancel() noexcept;
    void shutdownAndJoin() noexcept;

    [[nodiscard]] std::uint64_t currentGeneration() const noexcept;
    [[nodiscard]] TrackLoadState state() const noexcept;

private:
    struct Request {
        QString path;
        std::optional<ExternalTrackLoadSnapshot> external;
        std::uint64_t generation = 0;
        CompletionCallback completion;
        RenderChunkCallback renderChunk;
        VisualCompletionCallback visualCompletion;
    };

    void workerLoop();
    TrackLoadResult prepare(const Request& request);
    TrackVisualResult prepareVisuals(const Request& request,
                                     const QString& canonicalPath,
                                     const TrackMetadataSnapshot& metadata);
    [[nodiscard]] bool isCurrent(std::uint64_t generation) const noexcept;
    void publishState(std::uint64_t generation, TrackLoadState state) noexcept;
    [[nodiscard]] waveform::WaveformDemand waveformDemandSnapshot() const noexcept;

    const int m_waveformPointsPerSecond;
    AudioPageCache& m_audioPageCache;
    juce::AudioFormatManager m_formatManager;
    std::atomic<bool> m_autoCueEnabled {true};
    std::atomic<int> m_autoCueThresholdDb {-60};
    std::atomic<std::uint64_t> m_generation{0};
    std::atomic<TrackLoadState> m_state{TrackLoadState::Idle};
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<double> m_waveformSeekHintSec{0.0};
    mutable std::mutex m_demandMutex;
    waveform::WaveformDemand m_waveformDemand;
    mutable std::mutex m_mutex;
    std::condition_variable m_condition;
    std::optional<Request> m_pending;
    std::thread m_worker;
};
