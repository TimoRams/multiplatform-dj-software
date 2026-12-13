#include "WaveformTileRasterizer.h"

#include "WaveformRenderMath.h"
#include "WaveformSignal.h"
#include "waveform/WaveformLineStore.h"
#include "waveform/WaveformAggregator.h"
#include "waveform/WaveformVisualStyle.h"

#include <QElapsedTimer>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <semaphore>
#include <utility>

#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace waveform_render {
namespace {

// Raster work is visual fallback work, not a reason to compete with audio,
// decoding and Qt. One process-wide permit also makes per-item worker pools
// unnecessary.
constexpr std::ptrdiff_t kMaximumGlobalRasterWorkers = 1;

struct DisplayEnvelope {
    double minimum;
    double maximum;
    waveform_visual::BandEnergy energy;
};

template<typename Line>
DisplayEnvelope displayEnvelope(const Line& a, const Line& b, double fraction = 0.0)
{
    const auto band = [fraction](auto left, auto right) {
        return static_cast<float>(std::lerp(left, right, fraction) / 255.0);
    };
    return {std::lerp(a.minimum, b.minimum, fraction),
            std::lerp(a.maximum, b.maximum, fraction),
            {band(a.bass, b.bass), band(a.mid, b.mid),
             band(a.treble, b.treble), band(a.rms, b.rms)}};
}

const WaveformLine* availableLine(const WaveformLineStoreSnapshot& snapshot,
                                 std::uint32_t index) noexcept
{
    const auto chunkIndex = index / snapshot.chunkSize;
    if (chunkIndex >= snapshot.chunks->size())
        return nullptr;
    const auto& chunk = (*snapshot.chunks)[chunkIndex];
    const auto offset = index % snapshot.chunkSize;
    if (!chunk || !chunk->lines || offset >= chunk->lines->size())
        return nullptr;
    const auto& line = (*chunk->lines)[offset];
    return (line.flags & waveform_line_flags::kAvailable) ? &line : nullptr;
}

void updateWorst(std::atomic<std::uint64_t>& target, std::uint64_t value)
{
    auto previous = target.load(std::memory_order_relaxed);
    while (previous < value
           && !target.compare_exchange_weak(previous, value,
                                            std::memory_order_relaxed)) {
    }
}

std::counting_semaphore<kMaximumGlobalRasterWorkers>& rasterWorkPermits()
{
    static std::counting_semaphore<kMaximumGlobalRasterWorkers> permits(1);
    return permits;
}

std::size_t configuredCacheByteBudget() noexcept
{
    bool parsed = false;
    const int configuredMiB = qEnvironmentVariableIntValue(
        "BROCKDJ_WAVEFORM_CACHE_MB", &parsed);
    if (!parsed || configuredMiB <= 0)
        return WaveformTileRasterizer::defaultCacheByteBudget();

    constexpr std::size_t bytesPerMiB = 1024u * 1024u;
    return std::clamp(static_cast<std::size_t>(configuredMiB) * bytesPerMiB,
                      WaveformTileRasterizer::kMinimumCacheBytes,
                      WaveformTileRasterizer::kMaximumConfigurableCacheBytes);
}

int rasterWorkerNiceLevel() noexcept
{
    bool ok = false;
    const int configured = qEnvironmentVariableIntValue(
        "BROCKDJ_WAVEFORM_RASTER_NICE", &ok);
    // Workers still stay below the realtime callback thread; this just keeps
    // them from being starved under foreground GUI pressure.
    return std::clamp(ok ? configured : 4, 0, 19);
}

void lowerCurrentThreadPriority()
{
#ifdef __linux__
    const pid_t tid = static_cast<pid_t>(syscall(SYS_gettid));
    (void)setpriority(PRIO_PROCESS, static_cast<id_t>(tid),
                      rasterWorkerNiceLevel());
#endif
}

std::size_t hashCombine(std::size_t seed, std::size_t value) noexcept
{
    return seed ^ (value + 0x9e3779b97f4a7c15ULL + (seed << 6U) + (seed >> 2U));
}

constexpr std::array<int, 3> kMutedStemGrey{92, 95, 104};
constexpr int kMutedStemAlpha = 150;

void writeAntialiasedVerticalStroke(QImage& image,
                                    int physicalX,
                                    double top,
                                    double bottom,
                                    int red,
                                    int green,
                                    int blue,
                                    int maximumAlpha)
{
    const int height = image.height();
    if (physicalX < 0 || physicalX >= image.width() || height <= 0)
        return;
    top = std::clamp(top, 0.0, static_cast<double>(height));
    bottom = std::clamp(bottom, top, static_cast<double>(height));
    if (bottom <= top)
        return;
    const int first = std::clamp(static_cast<int>(std::floor(top)), 0, height - 1);
    const int last = std::clamp(static_cast<int>(std::ceil(bottom)) - 1,
                                first, height - 1);
    const auto fullInk = qPremultiply(qRgba(red, green, blue, maximumAlpha));
    const auto stride = image.bytesPerLine() / static_cast<qsizetype>(sizeof(QRgb));
    // Detach once per layer. QImage::scanLine() on each covered pixel pays
    // the mutable-image check repeatedly, especially across a tall RMS core.
    auto* target = reinterpret_cast<QRgb*>(image.scanLine(first)) + physicalX;
    for (int physicalY = first; physicalY <= last; ++physicalY) {
        const bool edge = physicalY == first || physicalY == last;
        const int alpha = edge ? static_cast<int>(std::lround(maximumAlpha
            * waveform_visual::verticalPixelCoverage(top, bottom, physicalY))) : maximumAlpha;
        if (alpha == 0)
            continue;
        auto& pixel = target[(physicalY - first) * stride];
        const auto ink = alpha == maximumAlpha ? fullInk : qPremultiply(qRgba(red, green, blue, alpha));
        if (alpha < 255) {
            const auto behind = [alpha](int channel) {
                return (channel * (255 - alpha) + 127) / 255;
            };
            pixel = qRgba(qRed(ink) + behind(qRed(pixel)),
                          qGreen(ink) + behind(qGreen(pixel)),
                          qBlue(ink) + behind(qBlue(pixel)),
                          alpha + behind(qAlpha(pixel)));
        } else {
            pixel = ink;
        }
    }
}

void writeVisualStroke(QImage& image, int physicalX, double top, double bottom,
                       const waveform_visual::WaveformVisual& visual,
                       double baseline, double scale, bool overview,
                       float audibleGain = 1.0f, float opacityScale = 1.0f)
{
    waveform_visual::drawLayers(visual, top, bottom, baseline, scale, overview,
        false, audibleGain, [&](const auto& layer, double begin, double end) {
            writeAntialiasedVerticalStroke(image, physicalX, begin, end,
                layer.color[0], layer.color[1], layer.color[2],
                static_cast<int>(std::lround(layer.opacity * opacityScale * 255.0f)));
        });
}

void writeEnvelopeContour(QImage& image, int x, double top, double bottom,
                          double upperWidth, double lowerWidth,
                          const waveform_visual::Rgb8& color, int alpha)
{
    const auto write = [&](double begin, double end) {
        writeAntialiasedVerticalStroke(image, x, begin, end,
                                       color[0], color[1], color[2], alpha);
    };
    if (bottom - top <= upperWidth + lowerWidth) {
        write(top, bottom);
    } else {
        write(top, top + upperWidth);
        write(bottom - lowerWidth, bottom);
    }
}

} // namespace

std::size_t RenderTileKeyHash::operator()(const RenderTileKey& key) const noexcept
{
    std::size_t value = std::hash<std::uint64_t>{}(key.trackGeneration);
    value = hashCombine(value, std::hash<std::uint64_t>{}(key.sourceRevision));
    value = hashCombine(value, std::hash<std::int64_t>{}(key.tileIndex));
    value = hashCombine(value,
                        std::hash<std::uint64_t>{}(key.physicalPixelsPerLineMicros));
    value = hashCombine(value, std::hash<std::uint32_t>{}(key.imageHeight));
    value = hashCombine(value, std::hash<std::uint16_t>{}(key.devicePixelRatioMillis));
    value = hashCombine(value, std::hash<std::uint8_t>{}(key.lodLevel));
    value = hashCombine(value,
                        std::hash<std::uint32_t>{}(key.visualStyleRevision));
    value = hashCombine(value, std::hash<std::uint32_t>{}(key.backgroundRgba));
    value = hashCombine(value, std::hash<std::uint8_t>{}(key.renderStyle));
    for (float knob : key.eq)
        value = hashCombine(value, std::hash<float>{}(knob));
    value = hashCombine(value, key.pcmId);
    return hashCombine(value, std::hash<std::uint64_t>{}(key.stemRevision));
}

WaveformTileRasterizer::WaveformTileRasterizer(
    std::function<void()> tileReadyCallback)
    : m_tileReadyCallback(std::move(tileReadyCallback)),
      m_cacheByteBudget(configuredCacheByteBudget())
{
    m_worker = std::thread([this] { run(); });
}

WaveformTileRasterizer::~WaveformTileRasterizer()
{
    {
        std::lock_guard lock(m_mutex);
        m_stopping.store(true, std::memory_order_release);
    }
    m_condition.notify_all();
    if (m_worker.joinable())
        m_worker.join();
}

RenderTileKey WaveformTileRasterizer::makeKey(
    const WaveformLineStoreSnapshot& snapshot,
    std::int64_t tileIndex,
    const RenderTileSpan& span,
    double physicalPixelsPerLine,
    int imageHeight,
    double devicePixelRatio,
    std::uint8_t lodLevel,
    std::uint32_t backgroundRgba,
    waveform_visual::WaveformRenderStyle style,
    std::uint64_t stemRevision) noexcept
{
    const auto rasterSource = renderTileRasterSourceSpan(
        span, physicalPixelsPerLine, snapshot.totalLineCount);
    return {
        snapshot.trackGeneration,
        waveform::WaveformLodPyramid::sourceRevision(
            snapshot, lodLevel, rasterSource.sourceBegin,
            rasterSource.sourceEnd),
        tileIndex,
        static_cast<std::uint64_t>(std::max(0.0,
            std::round(physicalPixelsPerLine * 1'000'000.0))),
        static_cast<std::uint32_t>(std::max(0, imageHeight)),
        static_cast<std::uint16_t>(std::clamp(
            std::lround(devicePixelRatio * 1000.0), 1L, 65'535L)),
        lodLevel,
        waveform_visual::revision(style),
        backgroundRgba,
        static_cast<std::uint8_t>(style),
        stemRevision
    };
}

std::shared_ptr<const RasterizedRenderTile>
WaveformTileRasterizer::find(const RenderTileKey& key)
{
    std::lock_guard lock(m_mutex);
    const auto found = m_cache.find(key);
    if (found == m_cache.end()) {
        m_cacheMisses.fetch_add(1, std::memory_order_relaxed);
        return {};
    }
    m_lru.splice(m_lru.begin(), m_lru, found->second.lruPosition);
    m_cacheHits.fetch_add(1, std::memory_order_relaxed);
    return found->second.tile;
}

bool WaveformTileRasterizer::isRequested(const RenderTileKey& key) const
{
    std::lock_guard lock(m_mutex);
    return m_pendingKeys.contains(key) || m_inFlightKeys.contains(key);
}

void WaveformTileRasterizer::request(RenderTileRequest request)
{
    if (!request.snapshot || !request.span.hasSource())
        return;

    {
        std::lock_guard lock(m_mutex);
        if (!m_workEnabled.load(std::memory_order_relaxed)
            || request.key.trackGeneration != m_activeTrackGeneration
            || m_cache.contains(request.key)
            || m_pendingKeys.contains(request.key)
            || m_inFlightKeys.contains(request.key)) {
            return;
        }

        // A knob sweep can produce targets faster than the worker paints.
        // Keep only the latest unstarted EQ request for a given tile.
        if (request.key.renderStyle == static_cast<std::uint8_t>(
                waveform_visual::WaveformRenderStyle::EqColor)) {
            std::erase_if(m_pending, [&](const RenderTileRequest& older) {
                if (older.key.tileIndex != request.key.tileIndex
                    || older.key.renderStyle != request.key.renderStyle
                    || older.key.eq == request.key.eq)
                    return false;
                m_pendingKeys.erase(older.key);
                return true;
            });
        }
        if (m_pending.size() >= kMaximumPendingRequests) {
            const auto worst = std::max_element(
                m_pending.begin(), m_pending.end(),
                [](const auto& left, const auto& right) {
                    return left.priority < right.priority;
                });
            if (worst != m_pending.end() && worst->priority > request.priority) {
                m_pendingKeys.erase(worst->key);
                m_pending.erase(worst);
            } else {
                return;
            }
        }
        m_pendingKeys.insert(request.key);
        m_pending.push_back(std::move(request));
    }
    m_condition.notify_one();
}

std::shared_ptr<const RasterizedOverview>
WaveformTileRasterizer::findOverview(const OverviewRenderKey& key) const
{
    std::lock_guard lock(m_mutex);
    const auto found = std::find_if(m_overviewCache.cbegin(),
                                    m_overviewCache.cend(),
                                    [&key](const auto& overview) {
                                        return overview && overview->key == key;
                                    });
    return found == m_overviewCache.cend() ? nullptr : *found;
}

void WaveformTileRasterizer::requestOverview(OverviewRenderRequest request)
{
    if (!request.samples || request.samples->empty())
        return;
    {
        std::lock_guard lock(m_mutex);
        if (!m_workEnabled.load(std::memory_order_relaxed)
            || request.key.trackGeneration != m_activeTrackGeneration
            || std::any_of(m_overviewCache.cbegin(), m_overviewCache.cend(),
                           [&request](const auto& overview) {
                               return overview && overview->key == request.key;
                           })
            || (m_pendingOverview && m_pendingOverview->key == request.key)
            || (m_overviewInFlightKey
                && *m_overviewInFlightKey == request.key)) {
            return;
        }
        // There is only one useful fallback: the newest visual generation.
        m_pendingOverview = std::move(request);
    }
    m_condition.notify_one();
}

void WaveformTileRasterizer::setWorkEnabled(bool enabled) noexcept
{
    const bool previous = m_workEnabled.exchange(enabled, std::memory_order_acq_rel);
    if (previous == enabled)
        return;

    if (!enabled) {
        m_workGeneration.fetch_add(1, std::memory_order_acq_rel);
        std::lock_guard lock(m_mutex);
        // These requests describe an old visual moment by the time audio
        // pressure clears. Dropping them is cheaper and safer than a catch-up
        // burst; the next scene sync republishes only its current viewport.
        m_pending.clear();
        m_pendingOverview.reset();
        m_pendingKeys.clear();
    }
    m_condition.notify_all();
}

void WaveformTileRasterizer::retainWindow(std::int64_t first, std::int64_t last,
                                          double viewportBegin, double viewportEnd, int direction)
{
    std::lock_guard lock(m_mutex);
    // Drop obsolete page leases after a seek or a missed frame. Previously
    // queued guard tiles can now be visible, so their old rank is stale.
    std::erase_if(m_pending, [&](const RenderTileRequest& tile) {
        if (tile.key.tileIndex >= first && tile.key.tileIndex <= last)
            return false;
        m_pendingKeys.erase(tile.key);
        return true;
    });
    for (auto& tile : m_pending)
        tile.priority = tileViewportPriority(tile.span.physicalBegin, tile.span.physicalEnd,
                                             viewportBegin, viewportEnd, direction).rank;
}

void WaveformTileRasterizer::cancelPendingTiles()
{
    std::lock_guard lock(m_mutex);
    m_pending.clear();
    m_pendingKeys.clear();
}

void WaveformTileRasterizer::setActiveTrackGeneration(std::uint64_t generation)
{
    // updatePaintNode calls this on every frame. Skip the worker's queue/cache
    // mutex when the track has not changed.
    if (m_activeTrackGeneration.load(std::memory_order_acquire) == generation)
        return;
    std::lock_guard lock(m_mutex);
    if (m_activeTrackGeneration.load(std::memory_order_relaxed) == generation)
        return;
    m_pending.clear();
    m_pendingOverview.reset();
    m_pendingKeys.clear();
    m_inFlightKeys.clear();
    m_overviewInFlightKey.reset();
    m_cache.clear();
    m_lru.clear();
    m_cacheBytes = 0;
    m_overviewCache.clear();
    m_activeTrackGeneration.store(generation, std::memory_order_release);
}

void WaveformTileRasterizer::clear()
{
    std::lock_guard lock(m_mutex);
    m_pending.clear();
    m_pendingOverview.reset();
    m_pendingKeys.clear();
    m_inFlightKeys.clear();
    m_overviewInFlightKey.reset();
    m_cache.clear();
    m_lru.clear();
    m_cacheBytes = 0;
    m_activeTrackGeneration.store(0, std::memory_order_release);
    m_overviewCache.clear();
}

WaveformTileRasterizer::Stats WaveformTileRasterizer::stats() const
{
    Stats result;
    result.cacheHits = m_cacheHits.load(std::memory_order_relaxed);
    result.cacheMisses = m_cacheMisses.load(std::memory_order_relaxed);
    result.rasterizedTiles = m_rasterizedTiles.load(std::memory_order_relaxed);
    result.discardedTiles = m_discardedTiles.load(std::memory_order_relaxed);
    result.worstRasterUsec = m_worstRasterUsec.load(std::memory_order_relaxed);
    result.totalRasterUsec = m_totalRasterUsec.load(std::memory_order_relaxed);
    result.workerCount = 1;
    result.activeWorkers = static_cast<std::size_t>(
        m_activeWorkers.load(std::memory_order_relaxed));
    result.maximumConcurrentWorkers = static_cast<std::size_t>(
        m_maximumConcurrentWorkers.load(std::memory_order_relaxed));
    std::lock_guard lock(m_mutex);
    result.cacheBytes = m_cacheBytes;
    result.cacheBudgetBytes = m_cacheByteBudget;
    result.cacheEntries = m_cache.size();
    result.pendingRequests = m_pending.size() + m_inFlightKeys.size()
        + (m_pendingOverview ? 1u : 0u) + (m_overviewInFlightKey ? 1u : 0u);
    result.workEnabled = m_workEnabled.load(std::memory_order_relaxed);
    return result;
}

void WaveformTileRasterizer::resetStats()
{
    m_cacheHits.store(0, std::memory_order_relaxed);
    m_cacheMisses.store(0, std::memory_order_relaxed);
    m_rasterizedTiles.store(0, std::memory_order_relaxed);
    m_discardedTiles.store(0, std::memory_order_relaxed);
    m_worstRasterUsec.store(0, std::memory_order_relaxed);
    m_totalRasterUsec.store(0, std::memory_order_relaxed);
    m_maximumConcurrentWorkers.store(
        m_activeWorkers.load(std::memory_order_relaxed),
        std::memory_order_relaxed);
}

void WaveformTileRasterizer::run()
{
    lowerCurrentThreadPriority();
    while (!m_stopping.load(std::memory_order_acquire)) {
        std::optional<RenderTileRequest> request;
        std::optional<OverviewRenderRequest> overviewRequest;
        std::uint64_t workGeneration = 0;
        {
            std::unique_lock lock(m_mutex);
            m_condition.wait(lock, [this] {
                return m_stopping.load(std::memory_order_relaxed)
                    || (m_workEnabled.load(std::memory_order_relaxed)
                        && ((!m_overviewInFlightKey && m_pendingOverview.has_value())
                            || !m_pending.empty()));
            });
            if (m_stopping.load(std::memory_order_relaxed))
                break;
            workGeneration = m_workGeneration.load(std::memory_order_acquire);
            if (!m_overviewInFlightKey && m_pendingOverview) {
                overviewRequest.emplace(std::move(*m_pendingOverview));
                m_overviewInFlightKey = overviewRequest->key;
                m_pendingOverview.reset();
            } else {
                const auto best = std::min_element(
                    m_pending.begin(), m_pending.end(),
                    [](const auto& left, const auto& right) {
                        return left.priority < right.priority;
                    });
                request.emplace(std::move(*best));
                m_pendingKeys.erase(request->key);
                m_inFlightKeys.insert(request->key);
                m_pending.erase(best);
            }
        }

        auto& permits = rasterWorkPermits();
        bool acquiredSlot = false;
        while (!m_stopping.load(std::memory_order_acquire) && !acquiredSlot) {
            acquiredSlot = permits.try_acquire_for(std::chrono::milliseconds(20));
        }
        if (!acquiredSlot)
            break;
        if (m_stopping.load(std::memory_order_acquire)) {
            permits.release();
            break;
        }
        if (!m_workEnabled.load(std::memory_order_acquire)
            || workGeneration
                != m_workGeneration.load(std::memory_order_acquire)) {
            {
                std::lock_guard lock(m_mutex);
                if (overviewRequest) {
                    if (m_overviewInFlightKey
                        && *m_overviewInFlightKey == overviewRequest->key) {
                        m_overviewInFlightKey.reset();
                    }
                } else if (request) {
                    m_inFlightKeys.erase(request->key);
                }
            }
            permits.release();
            continue;
        }

        const auto concurrent = m_activeWorkers.fetch_add(
            1, std::memory_order_relaxed) + 1;
        updateWorst(m_maximumConcurrentWorkers, concurrent);

        QElapsedTimer timer;
        timer.start();
        if (overviewRequest) {
            auto overview = rasterizeOverview(*overviewRequest);
            bool accepted = false;
            {
                std::lock_guard lock(m_mutex);
                if (m_overviewInFlightKey
                    && *m_overviewInFlightKey == overviewRequest->key) {
                    m_overviewInFlightKey.reset();
                }
                if (overview
                    && overview->key.trackGeneration == m_activeTrackGeneration
                    && m_workEnabled.load(std::memory_order_relaxed)
                    && workGeneration
                        == m_workGeneration.load(std::memory_order_relaxed)) {
                    m_overviewCache.erase(std::remove_if(
                        m_overviewCache.begin(), m_overviewCache.end(),
                        [&overview](const auto& cached) {
                            return cached && cached->key == overview->key;
                        }), m_overviewCache.end());
                    m_overviewCache.insert(m_overviewCache.begin(),
                                           std::move(overview));
                    if (m_overviewCache.size() > kMaximumOverviewCacheEntries)
                        m_overviewCache.pop_back();
                    accepted = true;
                }
            }
            m_activeWorkers.fetch_sub(1, std::memory_order_relaxed);
            permits.release();
            m_condition.notify_one();
            if (accepted)
                notifyTileReady();
            continue;
        }
        auto tile = rasterize(*request);
        const auto rasterUsec = static_cast<std::uint64_t>(
            timer.nsecsElapsed() / 1000);
        updateWorst(m_worstRasterUsec,
                    rasterUsec);
        m_totalRasterUsec.fetch_add(rasterUsec, std::memory_order_relaxed);
        m_rasterizedTiles.fetch_add(1, std::memory_order_relaxed);
        insert(std::move(tile), workGeneration);
        m_activeWorkers.fetch_sub(1, std::memory_order_relaxed);
        permits.release();
    }
}

void WaveformTileRasterizer::notifyTileReady()
{
    if (!m_tileReadyCallback)
        return;
    std::lock_guard lock(m_callbackMutex);
    m_tileReadyCallback();
}

std::shared_ptr<const RasterizedOverview>
WaveformTileRasterizer::rasterizeOverview(const OverviewRenderRequest& request)
{
    auto result = std::make_shared<RasterizedOverview>();
    result->key = request.key;
    if (!request.samples || request.samples->empty()
        || request.key.imageWidth == 0 || request.key.imageHeight == 0) {
        return result;
    }

    const int width = static_cast<int>(request.key.imageWidth);
    const int height = static_cast<int>(request.key.imageHeight);
    result->image = QImage(width, height, QImage::Format_ARGB32_Premultiplied);
    result->image.fill(Qt::transparent);
    const double centre = static_cast<double>(height) * 0.5;
    const double halfHeight = std::max(1.0, centre - 2.0);
    const auto totalLineCount = std::max(
        request.key.totalLineCount, request.key.sourceEnd);
    const auto sourceBegin = std::min(
        request.key.sourceBegin, totalLineCount);
    const auto sourceEnd = std::clamp(
        request.key.sourceEnd, sourceBegin, totalLineCount);
    if (sourceBegin >= sourceEnd || totalLineCount == 0)
        return result;

    const auto style = waveform_visual::normalizeStyle(request.key.renderStyle);
    const bool rgb = style == waveform_visual::WaveformRenderStyle::Rgb;
    for (int x = 0; x < width; ++x) {
        const long double sourceRange = static_cast<long double>(
            sourceEnd - sourceBegin);
        const long double lineBegin = static_cast<long double>(sourceBegin)
            + sourceRange * static_cast<long double>(x)
                / static_cast<long double>(width);
        const long double lineEnd = static_cast<long double>(sourceBegin)
            + sourceRange * static_cast<long double>(x + 1)
                / static_cast<long double>(width);
        const auto begin = std::min(request.samples->size() - 1,
            static_cast<std::size_t>(std::floor(
                lineBegin * static_cast<long double>(request.samples->size())
                / static_cast<long double>(totalLineCount))));
        const auto end = std::min(request.samples->size(),
            std::max(begin + 1, static_cast<std::size_t>(std::ceil(
                lineEnd * static_cast<long double>(request.samples->size())
                / static_cast<long double>(totalLineCount)))));
        float peak = 0.0f;
        waveform_visual::BandPower power;
        for (auto index = begin; index < end; ++index) {
            const auto& sample = (*request.samples)[index];
            peak = std::max({peak, sample.peak, sample.rms});
            power.add({sample.bass, sample.mid, sample.treble, sample.rms});
        }
        const auto bands = power.amplitudes();
        const float energy = waveform_visual::foldedEnergy(bands.rms, peak);
        if (energy <= 0.0f)
            continue;
        const auto visual = waveform_visual::map(style, bands);
        const double amplitude = rgb ? peak : waveform_visual::logarithmicAmplitude(energy);
        double top = centre - amplitude * halfHeight;
        double bottom = centre + amplitude * halfHeight;
        if (!rgb && bottom - top < 1.0) {
            const double middle = (top + bottom) * 0.5;
            top = middle - 0.5;
            bottom = middle + 0.5;
        }
        writeVisualStroke(result->image, x, top, bottom, visual,
                          centre, halfHeight, true);
    }
    return result;
}

void WaveformTileRasterizer::insert(
    std::shared_ptr<const RasterizedRenderTile> tile,
    std::uint64_t workGeneration)
{
    if (!tile)
        return;
    bool accepted = false;
    {
        std::lock_guard lock(m_mutex);
        m_inFlightKeys.erase(tile->key);
        if (tile->key.trackGeneration == m_activeTrackGeneration
            && m_workEnabled.load(std::memory_order_relaxed)
            && workGeneration
                == m_workGeneration.load(std::memory_order_relaxed)) {
            const auto bytes = static_cast<std::size_t>(tile->image.sizeInBytes());
            m_lru.push_front(tile->key);
            auto [position, inserted] = m_cache.emplace(
                tile->key, CacheEntry{tile, bytes, m_lru.begin()});
            if (inserted) {
                m_cacheBytes += bytes;
                evictToBudgetLocked();
                accepted = true;
            } else {
                m_lru.pop_front();
            }
        }
    }

    if (!accepted) {
        m_discardedTiles.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    notifyTileReady();
}

void WaveformTileRasterizer::evictToBudgetLocked()
{
    while ((!m_lru.empty())
           && (m_cacheBytes > m_cacheByteBudget
               || m_cache.size() > kMaximumCacheEntries)) {
        const auto key = m_lru.back();
        const auto found = m_cache.find(key);
        if (found != m_cache.end()) {
            m_cacheBytes -= found->second.bytes;
            m_cache.erase(found);
        }
        m_lru.pop_back();
    }
}

std::shared_ptr<const RasterizedRenderTile>
WaveformTileRasterizer::rasterize(const RenderTileRequest& request)
{
    auto result = std::make_shared<RasterizedRenderTile>();
    result->key = request.key;
    result->span = request.span;
    if (!request.snapshot || !request.snapshot->chunks || request.snapshot->chunkSize == 0
        || !request.span.hasSource()) {
        return result;
    }

    const int coreWidth = request.span.physicalWidth();
    const int imageWidth = coreWidth
        + 2 * kRenderTileFilterGutterPhysicalPixels;
    const int imageHeight = static_cast<int>(request.key.imageHeight);
    if (coreWidth <= 0 || coreWidth > kRenderTilePhysicalWidth
        || imageWidth != kRenderTileTexturePhysicalWidth
        || imageHeight <= 0) {
        return result;
    }

    result->image = QImage(imageWidth, imageHeight,
                           QImage::Format_ARGB32_Premultiplied);
    // Normal detail tiles replace the coarse overview with an opaque base.
    // The stem shader instead requests a transparent source and adds its own base.
    // Every physical column carries a source aggregate, so fractional GPU
    // translation interpolates adjacent audio columns instead of moving a
    // synthetic one-pixel picket-fence mask through the display grid.
    result->image.fill(qPremultiply(static_cast<QRgb>(request.key.backgroundRgba)));

    const auto verticalLayout = verticalMarkerLayout(
        static_cast<float>(request.logicalHeight));
    const double centerY = static_cast<double>(imageHeight) * 0.5;
    const double halfHeight = std::max(
        1.0, (request.logicalHeight - verticalLayout.waveformInset * 2.0)
            * request.devicePixelRatio * 0.5);
    bool allSourcePresent = true;
    const brockdj::stems::StemTrackData* stemData
        = request.stems && request.key.stemRevision != 0
            ? request.stems->data.get() : nullptr;
    const double linesPerSecond
        = static_cast<double>(request.snapshot->linesPerSecond);
    const bool interpolateEnvelope = request.physicalPixelsPerLine > 1.0;
    const bool useEnvelopeCurve = request.physicalPixelsPerLine >= kEnvelopeCurveMinPhysicalScale;
    const auto renderStyle = waveform_visual::normalizeStyle(request.key.renderStyle);
    const bool rgb = renderStyle == waveform_visual::WaveformRenderStyle::Rgb;
    const double contourZoom = std::clamp((request.physicalPixelsPerLine - 2.0) / 6.0, 0.0, 1.0);
    const double contourMix = contourZoom * contourZoom * (3.0 - 2.0 * contourZoom);
    const float fillOpacity = rgb ? 1.0f : static_cast<float>(std::lerp(1.0, 0.52, contourMix));
    const auto contourAlpha = rgb ? 115
        : renderStyle == waveform_visual::WaveformRenderStyle::EqColor
        ? static_cast<int>(std::lround(42.0 + 116.0 * contourMix)) : 0;
    const double contourWidth = 1.5 * request.devicePixelRatio;
    const double slopeScale = contourAlpha > 0
        ? halfHeight / (32767.0 * request.physicalPixelsPerLine) : 0.0;

    const auto* peaks = request.detailPeaks.get();
    const double framesPerLine = peaks && renderStyle != waveform_visual::WaveformRenderStyle::ThreeBand
        ? static_cast<double>(peaks->size()) / request.snapshot->totalLineCount : 0.0;
    const double framesPerPixel = framesPerLine / request.physicalPixelsPerLine;
    const bool fine = framesPerPixel > 0.0;
    const double sampleRate = request.pcm ? request.pcm->rate : request.sourceRate;
    const double spp = sampleRate > 0 && linesPerSecond > 0
        ? sampleRate / (linesPerSecond * request.physicalPixelsPerLine) : 0;
    const double pcmMix = request.pcm && spp > 0 ? 1.0 - smoothTransition(spp, 10, 32) : 0;
    const double density = densityMix(spp);
    const bool coarseDensity = !fine && !interpolateEnvelope && density > 0
        && renderStyle != waveform_visual::WaveformRenderStyle::ThreeBand;
    const waveform_visual::EqProjection eq(request.key.eq);
    SignalDensity histogram(imageHeight);
    std::vector<float> gains;
    if (pcmMix > 0 && stemData)
        gains.assign(imageWidth, 1.f);
    // A resolved frame has one signed position. Bring its measured range
    // back gradually as multiple frames share a pixel, without adding a fill.
    const double rangeWeight = std::clamp((framesPerPixel - 1.0) * 2.0, 0.0, 1.0);
    const auto sampleAt = [&](double position) {
        const auto last = peaks->size() - 1;
        position = std::clamp(position - 0.5, 0.0, static_cast<double>(last));
        const auto left = static_cast<qsizetype>(position);
        const auto midpoint = [&](qsizetype index) {
            const auto& peak = peaks->at(std::clamp(index, qsizetype{0}, last));
            return (peak.minSample + peak.maxSample) / (2.0 * 127.0);
        };
        return sampleEnvelopeCurve(midpoint(left - 1), midpoint(left),
            midpoint(left + 1), midpoint(left + 2), position - left).value;
    };
    // Keep spectral ink independent of stroke coverage. Composite once in
    // premultiplied space even where several oscillations overlap.
    QImage signalColors;
    if (fine || pcmMix > 0) {
        signalColors = QImage(imageWidth, 1, QImage::Format_ARGB32);
        signalColors.fill(Qt::transparent);
    }
    SignalStroke signalPath(imageWidth, imageHeight, request.devicePixelRatio);
    SignalStroke mutedPath(imageWidth, imageHeight, request.devicePixelRatio);
    int previousSignalColumn = -2;
    int previousMutedColumn = -2;

    for (int physicalX = -kRenderTileFilterGutterPhysicalPixels;
         physicalX < coreWidth + kRenderTileFilterGutterPhysicalPixels;
         ++physicalX) {
        const bool coreColumn = physicalX >= 0 && physicalX < coreWidth;
        const int imageX = physicalX
            + kRenderTileFilterGutterPhysicalPixels;
        const auto globalPhysicalX = request.span.physicalBegin + physicalX;
        if (!isWaveformStrokeColumn(globalPhysicalX))
            continue;
        if (!physicalStrokeIntersectsTrack(
                globalPhysicalX, request.physicalPixelsPerLine,
                request.snapshot->totalLineCount)) {
            continue;
        }

        const double sourceBeginExact = std::max(0.0,
            static_cast<double>(globalPhysicalX)
                / request.physicalPixelsPerLine);
        const double sourceEndExact = std::min(
            static_cast<double>(request.snapshot->totalLineCount),
            static_cast<double>(globalPhysicalX
                + kWaveformStrokePitchPhysicalPixels)
                / request.physicalPixelsPerLine);
        const auto& snapshot = *request.snapshot;
        const auto lastLine = snapshot.totalLineCount - 1;
        DisplayEnvelope envelope{};
        double upperSlope = 0.0;
        double lowerSlope = 0.0;
        if (fine || pcmMix == 1) {
            // Weight each line by its overlap with the pixel. A minimum
            // window of one line smoothly becomes centre interpolation at
            // close zoom. Signed geometry comes from the fine peaks below.
            const double center = std::midpoint(sourceBeginExact, sourceEndExact);
            const double begin = std::max(0.0, std::min(sourceBeginExact, center - 0.5));
            const double end = std::min(static_cast<double>(snapshot.totalLineCount),
                                        std::max(sourceEndExact, center + 0.5));
            bool hasSource = false;
            waveform_visual::BandPower power;
            for (auto i = static_cast<std::uint32_t>(begin); i < end; ++i) {
                const auto* line = availableLine(snapshot, i);
                if (!line) {
                    if (coreColumn)
                        allSourcePresent = false;
                    continue;
                }
                // The interpolation halo alone cannot fill an unpublished column.
                hasSource |= i < sourceEndExact && i + 1.0 > sourceBeginExact;
                const double overlap = std::min(end, i + 1.0)
                    - std::max(begin, static_cast<double>(i));
                power.add({line->bass / 255.f, line->mid / 255.f,
                           line->treble / 255.f, line->rms / 255.f}, overlap);
            }
            if (!hasSource && pcmMix == 0)
                continue;
            envelope.energy = power.amplitudes();
        } else if (interpolateEnvelope) {
            // Canonical envelopes are measured over a line, so place each
            // measurement at its centre. Never bridge unanalysed audio.
            const double linePosition = std::clamp(
                std::midpoint(sourceBeginExact, sourceEndExact) - 0.5,
                0.0, static_cast<double>(lastLine));
            const auto left = static_cast<std::uint32_t>(linePosition);
            const double fraction = linePosition - left;
            const auto* a = availableLine(snapshot, left);
            const auto* b = (fraction > 0.0 || (useEnvelopeCurve && left < lastLine))
                ? availableLine(snapshot, left + 1) : a;
            if (a && b) {
                envelope = displayEnvelope(*a, *b, fraction);
                double maximumSlope = b->maximum - a->maximum;
                double minimumSlope = b->minimum - a->minimum;
                if (useEnvelopeCurve && left < lastLine) {
                    const auto* previous = left > 0 ? availableLine(snapshot, left - 1) : nullptr;
                    const auto* next = lastLine - left >= 2 ? availableLine(snapshot, left + 2) : nullptr;
                    const auto upper = sampleEnvelopeCurve(previous ? previous->maximum : a->maximum,
                        a->maximum, b->maximum, next ? next->maximum : b->maximum, fraction);
                    const auto lower = sampleEnvelopeCurve(previous ? previous->minimum : a->minimum,
                        a->minimum, b->minimum, next ? next->minimum : b->minimum, fraction);
                    envelope.maximum = upper.value;
                    envelope.minimum = lower.value;
                    maximumSlope = upper.slope;
                    minimumSlope = lower.slope;
                    if (envelope.maximum < envelope.minimum) {
                        envelope.maximum = envelope.minimum = std::midpoint(upper.value, lower.value);
                        maximumSlope = minimumSlope = std::midpoint(upper.slope, lower.slope);
                    }
                }
                if (contourAlpha > 0) {
                    upperSlope = std::abs(maximumSlope) * slopeScale;
                    lowerSlope = std::abs(minimumSlope) * slopeScale;
                }
            } else {
                if (coreColumn)
                    allSourcePresent = false;
                const auto* own = fraction < 0.5 ? a : b;
                if (!own)
                    continue;
                envelope = displayEnvelope(*own, *own);
            }
        } else {
            const auto begin = std::min(static_cast<std::uint32_t>(sourceBeginExact), lastLine);
            const auto end = std::clamp(static_cast<std::uint32_t>(std::ceil(sourceEndExact)),
                                        begin + 1, snapshot.totalLineCount);
            const auto column = waveform::aggregateWaveformColumn(
                snapshot, {begin, end}, waveform::ColumnPurpose::Desktop);
            if (coreColumn && !column.complete)
                allSourcePresent = false;
            if (!column.hasData)
                continue;
            envelope = displayEnvelope(column, column);
        }

        if (coreColumn)
            result->hasAnySourceData = true;
        const float eqGain = renderStyle == waveform_visual::WaveformRenderStyle::EqColor
            ? eq.apply(envelope.energy) : 1.f;
        const auto visual = waveform_visual::map(renderStyle, envelope.energy);
        float audible = 1.0f;
        if (stemData && linesPerSecond > 0.0) {
            const double samplesPerLine = stemData->sampleRate() / linesPerSecond;
            std::array<float, brockdj::stems::kStemCount> energy{};
            if (stemData->playbackEnvelopeEnergy(
                    static_cast<std::int64_t>(std::floor(sourceBeginExact * samplesPerLine)),
                    static_cast<std::int64_t>(std::ceil(sourceEndExact * samplesPerLine)),
                    energy)) {
                audible = brockdj::stems::stemAudibleAmplitudeRatio(
                    energy, request.stems->gains);
            }
        }
        const auto& color = visual.geometryColor;
        if (fine || pcmMix > 0)
            signalColors.setPixel(imageX, 0, qRgba(color[0], color[1], color[2], 245));
        if (!gains.empty())
            gains[imageX] = audible;
        if (pcmMix == 1) {
            if (coreColumn)
                ++result->renderedColumns;
            continue;
        }
        if (fine) {
            const double begin = sourceBeginExact * framesPerLine;
            const double end = sourceEndExact * framesPerLine;
            const double startAmplitude = sampleAt(begin);
            const double endAmplitude = sampleAt(end);
            // Preserve turning points at their actual subpixel times. A
            // monotone section needs only its two shared boundary samples.
            double low = std::min(startAmplitude, endAmplitude);
            double high = std::max(startAmplitude, endAmplitude);
            double lowTime = -1.0, highTime = -1.0;
            const auto first = static_cast<qsizetype>(std::ceil(begin - 0.5));
            for (auto i = first; framesPerPixel > 1.0 && i < peaks->size() && i + 0.5 < end; ++i) {
                const auto& peak = peaks->at(i);
                const double midpoint = (peak.minSample + peak.maxSample) / (2.0 * 127.0);
                const double radius = rangeWeight * (peak.maxSample - peak.minSample) / (2.0 * 127.0);
                if (midpoint - radius < low) {
                    low = midpoint - radius;
                    lowTime = i + 0.5;
                }
                if (midpoint + radius > high) {
                    high = midpoint + radius;
                    highTime = i + 0.5;
                }
            }
            if (density > 0 && audible > 0) {
                const double scale = halfHeight * audible * eqGain / 127.0;
                for (auto i = static_cast<qsizetype>(begin); i < peaks->size() && i < end; ++i) {
                    const auto& peak = peaks->at(i);
                    const double overlap = std::min(end, i + 1.0) - std::max(begin, static_cast<double>(i));
                    histogram.add(centerY - peak.maxSample * scale, centerY - peak.minSample * scale,
                                  float(overlap));
                }
                histogram.composite(result->image, imageX, color, float(density));
            }
            const auto extend = [&](SignalStroke& path, int& previousColumn, float gain) {
                const auto point = [&](double time, double amplitude) {
                    return QPointF(imageX + (time - begin) / framesPerPixel,
                                   centerY - std::clamp(amplitude * gain * eqGain, -1.0, 1.0) * halfHeight);
                };
                if (previousColumn + 1 != imageX)
                    path.moveTo(point(begin, startAmplitude));
                if (framesPerPixel <= 1.0 && first + 0.5 > begin && first + 0.5 < end) {
                    // Keep the measured centre even on a monotone segment.
                    path.lineTo(point(first + 0.5, sampleAt(first + 0.5)));
                } else if (lowTime >= 0.0 && lowTime < highTime) {
                    path.lineTo(point(lowTime, low));
                }
                if (highTime >= 0.0)
                    path.lineTo(point(highTime, high));
                if (lowTime >= 0.0 && lowTime >= highTime)
                    path.lineTo(point(lowTime, low));
                path.lineTo(point(end, endAmplitude));
                previousColumn = imageX;
            };
            if (audible < 1.0f)
                extend(mutedPath, previousMutedColumn, 1.0f);
            if (audible > 0.0f)
                extend(signalPath, previousSignalColumn, audible);
            if (coreColumn)
                ++result->renderedColumns;
            continue;
        }
        // Long sets, imported and still-analysing tracks may only have
        // canonical signed ranges. Fold them in exactly the same histogram.
        if (coarseDensity && audible > 0) {
            const double scale = halfHeight * audible * eqGain / 32767.0;
            for (auto i = static_cast<std::uint32_t>(sourceBeginExact); i < sourceEndExact; ++i) {
                if (const auto* line = availableLine(snapshot, i)) {
                    const double overlap = std::min(sourceEndExact, i + 1.0)
                        - std::max(sourceBeginExact, static_cast<double>(i));
                    histogram.add(centerY - line->maximum * scale, centerY - line->minimum * scale,
                                  float(overlap));
                }
            }
            histogram.composite(result->image, imageX, color, float(density));
        }
        const float envelopeOpacity = coarseDensity ? float(1 - 0.84 * density) : 1.f;
        double top = centerY
            - std::clamp(envelope.maximum * eqGain / 32767.0, -1.0, 1.0) * halfHeight;
        double bottom = centerY
            - std::clamp(envelope.minimum * eqGain / 32767.0, -1.0, 1.0) * halfHeight;
        // Long tracks and progressive tiles have only canonical extrema.
        // Join disjoint ranges halfway across their gap without forcing a
        // zero crossing or reaching into a missing source chunk.
        if (renderStyle != waveform_visual::WaveformRenderStyle::ThreeBand) {
            const auto join = [&](double low, double high) {
                const double otherTop = centerY - high * eqGain / 32767.0 * halfHeight;
                const double otherBottom = centerY - low * eqGain / 32767.0 * halfHeight;
                if (otherBottom < top)
                    top = std::midpoint(top, otherBottom);
                if (otherTop > bottom)
                    bottom = std::midpoint(bottom, otherTop);
            };
            if (interpolateEnvelope) {
                const double gap = (upperSlope + lowerSlope) * 0.5 - (bottom - top);
                if (gap > 0.0) {
                    top -= gap * 0.5;
                    bottom += gap * 0.5;
                }
            } else {
                const auto first = static_cast<std::uint32_t>(sourceBeginExact);
                const auto stop = static_cast<std::uint32_t>(std::ceil(sourceEndExact));
                if (first > 0)
                    if (const auto* previous = availableLine(snapshot, first - 1))
                        join(previous->minimum, previous->maximum);
                if (stop <= lastLine)
                    if (const auto* next = availableLine(snapshot, stop))
                        join(next->minimum, next->maximum);
            }
        }
        if ((top != centerY || bottom != centerY) && bottom - top < 1.0) {
            const double middle = (top + bottom) * 0.5;
            top = middle - 0.5;
            bottom = middle + 0.5;
        }

        const auto writeEnvelope = [&](double y0, double y1, float amplitudeRatio) {
            writeVisualStroke(result->image, imageX, y0, y1, visual, centerY,
                              halfHeight, false, amplitudeRatio, fillOpacity * envelopeOpacity);
            if (contourAlpha > 0) {
                // A steeper edge needs more vertical coverage to stay connected.
                writeEnvelopeContour(result->image, imageX, y0, y1,
                    contourWidth + upperSlope * amplitudeRatio,
                    contourWidth + lowerSlope * amplitudeRatio,
                    visual.geometryColor, int(contourAlpha * envelopeOpacity));
            }
        };
        if (audible < 1.0f) {
            // Match the animated stem overlay's continuous fade near unity.
            const float ghost = kMutedStemAlpha * std::clamp((1.0f - audible) * 8.0f, 0.0f, 1.0f);
            writeAntialiasedVerticalStroke(
                result->image, imageX, top, bottom, kMutedStemGrey[0],
                kMutedStemGrey[1], kMutedStemGrey[2],
                static_cast<int>(std::lround(ghost * fillOpacity)));
            if (!rgb && contourMix > 0) {
                writeEnvelopeContour(result->image, imageX, top, bottom,
                    contourWidth + upperSlope, contourWidth + lowerSlope,
                    {kMutedStemGrey[0], kMutedStemGrey[1], kMutedStemGrey[2]},
                    static_cast<int>(std::lround(ghost * contourMix)));
            }
            const double audibleTop = centerY - (centerY - top) * audible;
            const double audibleBottom = centerY + (bottom - centerY) * audible;
            if (audibleBottom - audibleTop >= 0.25)
                writeEnvelope(audibleTop, audibleBottom, audible);
        } else {
            writeEnvelope(top, bottom, 1.0f);
        }
        if (coreColumn)
            ++result->renderedColumns;
    }
    mutedPath.composite(result->image, nullptr, qRgba(111, 121, 138, 105));
    signalPath.composite(result->image, &signalColors, 0, float(1.0 - 0.67 * density));
    if (pcmMix > 0) {
        QImage pcm;
        if (pcmMix < 1) {
            pcm = QImage(result->image.size(), result->image.format());
            pcm.fill(qPremultiply(static_cast<QRgb>(request.key.backgroundRgba)));
        }
        paintPcmWindow(pcmMix < 1 ? pcm : result->image, *request.pcm, spp,
                       request.span.physicalBegin - kRenderTileFilterGutterPhysicalPixels,
                       halfHeight, request.devicePixelRatio, signalColors,
                       renderStyle == waveform_visual::WaveformRenderStyle::ThreeBand, gains);
        if (pcmMix < 1)
            blendTile(result->image, pcm, pcmMix);
    }
    result->hasCompleteSourceData = allSourcePresent && result->hasAnySourceData;
    return result;
}

} // namespace waveform_render
