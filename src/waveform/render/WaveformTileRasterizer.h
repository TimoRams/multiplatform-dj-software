#pragma once

#include "domain/TrackData.h"
#include "WaveformRenderMath.h"
#include "waveform/WaveformVisualStyle.h"
#include "stems/StemWaveformOverlay.h"

#include <QImage>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <list>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

struct WaveformLineStoreSnapshot;

namespace waveform_render {

struct RenderTileKey final {
    std::uint64_t trackGeneration = 0;
    std::uint64_t sourceRevision = 0;
    std::int64_t tileIndex = 0;
    std::uint64_t physicalPixelsPerLineMicros = 0;
    std::uint32_t imageHeight = 0;
    std::uint16_t devicePixelRatioMillis = 1000;
    std::uint8_t lodLevel = 0;
    std::uint32_t visualStyleRevision = 0;
    std::uint32_t backgroundRgba = 0xff101114u;
    std::uint8_t renderStyle = static_cast<std::uint8_t>(
        waveform_visual::kDefaultRenderStyle);
    // Non-zero while muted stems are greyed out (StemWaveformOverlay).
    std::uint64_t stemRevision = 0;
    std::uint64_t pcmId = 0;
    std::array<float, 3> eq{};

    bool operator==(const RenderTileKey&) const noexcept = default;
};

struct WaveformViewKey final {
    std::uint64_t trackGeneration = 0;
    std::uint64_t physicalPixelsPerLineMicros = 0;
    std::uint32_t imageHeight = 0;
    std::uint16_t devicePixelRatioMillis = 1000;
    std::uint8_t lodLevel = 0;
    std::uint32_t visualStyleRevision = 0;
    std::uint32_t backgroundRgba = 0xff101114u;
    std::uint8_t renderStyle = static_cast<std::uint8_t>(
        waveform_visual::kDefaultRenderStyle);

    bool operator==(const WaveformViewKey&) const noexcept = default;
};

[[nodiscard]] inline WaveformViewKey viewKeyFor(
    const RenderTileKey& key) noexcept
{
    return {key.trackGeneration, key.physicalPixelsPerLineMicros,
            key.imageHeight, key.devicePixelRatioMillis, key.lodLevel,
            key.visualStyleRevision, key.backgroundRgba, key.renderStyle};
}

struct RenderTileKeyHash final {
    [[nodiscard]] std::size_t operator()(const RenderTileKey& key) const noexcept;
};

[[nodiscard]] inline bool currentRenderTileKey(
    const std::optional<RenderTileKey>& displayed,
    const RenderTileKey& required) noexcept
{
    return displayed && *displayed == required;
}

[[nodiscard]] inline bool canKeepDisplayedRenderTile(
    RenderTileKey displayed, const RenderTileKey& required) noexcept
{
    displayed.sourceRevision = required.sourceRevision;
    displayed.stemRevision = required.stemRevision;
    displayed.pcmId = required.pcmId;
    displayed.eq = required.eq;
    return displayed == required;
}

struct RasterizedRenderTile final {
    RenderTileKey key;
    RenderTileSpan span;
    QImage image;
    std::uint64_t renderedColumns = 0;
    bool hasAnySourceData = false;
    bool hasCompleteSourceData = false;
};

struct PcmWindow {
    // Each span points into an immutable, pinned page. The owner releases
    // the read guards immediately after rasterization or cancellation.
    std::shared_ptr<const void> owner;
    std::vector<std::span<const float>> channels;
    std::int64_t firstSample = 0;
    int channelCount = 0;
    double rate = 0;
    // The app supplies the actual channel EQ with zero state per window.
    std::function<float(int, float)> equalize;
};

struct RenderTileRequest final {
    RenderTileKey key;
    RenderTileSpan span;
    std::shared_ptr<const WaveformLineStoreSnapshot> snapshot;
    double physicalPixelsPerLine = 0.0;
    double logicalHeight = 0.0;
    double devicePixelRatio = 1.0;
    double priority = 0.0;
    // Must match key.stemRevision; null draws the plain mix.
    std::shared_ptr<const brockdj::stems::StemWaveformOverlay> stems;
    std::shared_ptr<const QVector<TrackData::PeakFrame>> detailPeaks;
    std::shared_ptr<const PcmWindow> pcm;
    double sourceRate = 0;
};

struct OverviewSample final {
    float rms = 0.0f;
    float bass = 0.0f;
    float mid = 0.0f;
    float treble = 0.0f;
    float peak = 0.0f;
};

struct OverviewRenderKey final {
    std::uint64_t trackGeneration = 0;
    std::uint64_t sourceRevision = 0;
    std::uint32_t imageWidth = 0;
    std::uint32_t imageHeight = 0;
    std::uint32_t sourceBegin = 0;
    std::uint32_t sourceEnd = 0;
    std::uint32_t totalLineCount = 0;
    std::uint8_t renderStyle = static_cast<std::uint8_t>(
        waveform_visual::kDefaultRenderStyle);
    std::uint32_t visualStyleRevision = waveform_visual::revision(
        waveform_visual::kDefaultRenderStyle);

    bool operator==(const OverviewRenderKey&) const noexcept = default;
};

struct OverviewRenderRequest final {
    OverviewRenderKey key;
    std::shared_ptr<const std::vector<OverviewSample>> samples;
};

struct RasterizedOverview final {
    OverviewRenderKey key;
    QImage image;
};

class WaveformTileRasterizer final
{
public:
    static constexpr std::size_t kDesktopCacheBytes = 48u * 1024u * 1024u;
    static constexpr std::size_t kArm64CacheBytes = 16u * 1024u * 1024u;
    static constexpr std::size_t kMinimumCacheBytes = 4u * 1024u * 1024u;
    static constexpr std::size_t kMaximumConfigurableCacheBytes =
        256u * 1024u * 1024u;
    static constexpr std::size_t kMaximumCacheEntries = 64;
    static constexpr std::size_t kMaximumPendingRequests = 64;
    // One variant for each user-selectable style. Keeping this bounded prevents
    // a style switch from multiplying large fallback-image memory.
    static constexpr std::size_t kMaximumOverviewCacheEntries = 3;

    struct Stats final {
        std::uint64_t cacheHits = 0;
        std::uint64_t cacheMisses = 0;
        std::uint64_t rasterizedTiles = 0;
        std::uint64_t discardedTiles = 0;
        std::uint64_t worstRasterUsec = 0;
        std::uint64_t totalRasterUsec = 0;
        std::size_t workerCount = 0;
        std::size_t activeWorkers = 0;
        std::size_t maximumConcurrentWorkers = 0;
        std::size_t cacheBytes = 0;
        std::size_t cacheBudgetBytes = 0;
        std::size_t cacheEntries = 0;
        std::size_t pendingRequests = 0;
        bool workEnabled = true;
    };

    explicit WaveformTileRasterizer(std::function<void()> tileReadyCallback);
    ~WaveformTileRasterizer();

    WaveformTileRasterizer(const WaveformTileRasterizer&) = delete;
    WaveformTileRasterizer& operator=(const WaveformTileRasterizer&) = delete;

    [[nodiscard]] std::shared_ptr<const RasterizedRenderTile>
    find(const RenderTileKey& key);
    [[nodiscard]] bool isRequested(const RenderTileKey& key) const;
    void request(RenderTileRequest request);
    [[nodiscard]] std::shared_ptr<const RasterizedOverview>
    findOverview(const OverviewRenderKey& key) const;
    void requestOverview(OverviewRenderRequest request);
    // Audio pressure may suspend disposable visual work. Disabling is
    // non-blocking: queued work is discarded and at most the already-running
    // bounded tile is allowed to finish. Re-enabling accepts fresh viewport
    // requests; it never performs catch-up work.
    void setWorkEnabled(bool enabled) noexcept;
    [[nodiscard]] bool workEnabled() const noexcept
    {
        return m_workEnabled.load(std::memory_order_acquire);
    }
    // A zoom gesture supersedes queued work for older scales. Cached tiles are
    // retained so zooming back remains instant; only not-yet-started requests
    // are discarded.
    void cancelPendingTiles();
    void retainWindow(std::int64_t first, std::int64_t last, double viewportBegin,
                      double viewportEnd, int direction);
    void setActiveTrackGeneration(std::uint64_t generation);
    void clear();
    [[nodiscard]] Stats stats() const;
    void resetStats();
    [[nodiscard]] static constexpr std::size_t defaultCacheByteBudget() noexcept
    {
#if defined(__aarch64__) || defined(_M_ARM64)
        return kArm64CacheBytes;
#else
        return kDesktopCacheBytes;
#endif
    }

    [[nodiscard]] static RenderTileKey makeKey(
        const WaveformLineStoreSnapshot& snapshot,
        std::int64_t tileIndex,
        const RenderTileSpan& span,
        double physicalPixelsPerLine,
        int imageHeight,
        double devicePixelRatio,
        std::uint8_t lodLevel = 0,
        std::uint32_t backgroundRgba = 0xff101114u,
        waveform_visual::WaveformRenderStyle style
            = waveform_visual::kDefaultRenderStyle,
        std::uint64_t stemRevision = 0) noexcept;

private:
    struct CacheEntry final {
        std::shared_ptr<const RasterizedRenderTile> tile;
        std::size_t bytes = 0;
        std::list<RenderTileKey>::iterator lruPosition;
    };

    void run();
    void notifyTileReady();
    void insert(std::shared_ptr<const RasterizedRenderTile> tile,
                std::uint64_t workGeneration);
    void evictToBudgetLocked();
    [[nodiscard]] static std::shared_ptr<const RasterizedRenderTile>
    rasterize(const RenderTileRequest& request);
    [[nodiscard]] static std::shared_ptr<const RasterizedOverview>
    rasterizeOverview(const OverviewRenderRequest& request);

    std::function<void()> m_tileReadyCallback;
    mutable std::mutex m_mutex;
    std::condition_variable m_condition;
    std::deque<RenderTileRequest> m_pending;
    std::optional<OverviewRenderRequest> m_pendingOverview;
    std::unordered_set<RenderTileKey, RenderTileKeyHash> m_pendingKeys;
    std::unordered_set<RenderTileKey, RenderTileKeyHash> m_inFlightKeys;
    std::optional<OverviewRenderKey> m_overviewInFlightKey;
    std::unordered_map<RenderTileKey, CacheEntry, RenderTileKeyHash> m_cache;
    std::list<RenderTileKey> m_lru;
    std::size_t m_cacheBytes = 0;
    std::size_t m_cacheByteBudget = defaultCacheByteBudget();
    std::atomic<std::uint64_t> m_activeTrackGeneration{0};
    std::vector<std::shared_ptr<const RasterizedOverview>> m_overviewCache;
    std::atomic<bool> m_stopping{false};
    std::thread m_worker;
    std::mutex m_callbackMutex;
    std::atomic<bool> m_workEnabled{true};
    // Incremented whenever disposable work is suspended. A job already
    // dequeued by a worker may finish its bounded CPU loop, but a stale
    // generation can never enter the cache or wake the GUI after re-enable.
    std::atomic<std::uint64_t> m_workGeneration{1};

    std::atomic<std::uint64_t> m_cacheHits{0};
    std::atomic<std::uint64_t> m_cacheMisses{0};
    std::atomic<std::uint64_t> m_rasterizedTiles{0};
    std::atomic<std::uint64_t> m_discardedTiles{0};
    std::atomic<std::uint64_t> m_worstRasterUsec{0};
    std::atomic<std::uint64_t> m_totalRasterUsec{0};
    std::atomic<std::uint64_t> m_activeWorkers{0};
    std::atomic<std::uint64_t> m_maximumConcurrentWorkers{0};
};

} // namespace waveform_render
