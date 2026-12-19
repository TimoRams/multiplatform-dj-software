#pragma once

#include <QPointer>
#include <QColor>
#include <QQuickItem>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>

#include "deck/DjEngine.h"
#include "waveform/WaveformTypes.h"
#include "waveform/WaveformVisualStyle.h"

namespace waveform_render {
class WaveformTileRasterizer;
}
namespace brockdj::stems {
struct StemWaveformOverlay;
}
class StemWaveformAnimator;

class ScrollingWaveformItem : public QQuickItem
{
    Q_OBJECT
    Q_PROPERTY(bool numberedCues MEMBER m_numberedCues NOTIFY numberedCuesChanged)
    Q_PROPERTY(DjEngine* engine READ engine WRITE setEngine NOTIFY engineChanged)
    Q_PROPERTY(float pixelsPerPoint READ pixelsPerPoint WRITE setPixelsPerPoint NOTIFY pixelsPerPointChanged)
    Q_PROPERTY(double tempoRatio READ tempoRatio NOTIFY tempoRatioChanged)
    Q_PROPERTY(double effectivePixelsPerSecond READ effectivePixelsPerSecond
               NOTIFY effectivePixelsPerSecondChanged)
    Q_PROPERTY(QColor backgroundColor READ backgroundColor WRITE setBackgroundColor
               NOTIFY backgroundColorChanged)
    Q_PROPERTY(int renderStyle READ renderStyle WRITE setRenderStyle
               NOTIFY renderStyleChanged)
    Q_PROPERTY(double playheadPosition READ playheadPosition WRITE setPlayheadPosition
               NOTIFY playheadPositionChanged)
    Q_PROPERTY(bool rasterWorkEnabled READ rasterWorkEnabled WRITE setRasterWorkEnabled
               NOTIFY rasterWorkEnabledChanged)
    Q_PROPERTY(bool slipPreview READ slipPreview WRITE setSlipPreview NOTIFY slipPreviewChanged)
    Q_PROPERTY(bool clipUpperHalf READ clipUpperHalf WRITE setClipUpperHalf NOTIFY clipUpperHalfChanged)
    Q_PROPERTY(bool contentReady READ contentReady NOTIFY contentReadyChanged)
    QML_ELEMENT

public:
    explicit ScrollingWaveformItem(QQuickItem* parent = nullptr);
    ~ScrollingWaveformItem() override;

    [[nodiscard]] DjEngine* engine() const;
    void setEngine(DjEngine* engine);

    [[nodiscard]] float pixelsPerPoint() const noexcept { return m_pixelsPerPoint; }
    void setPixelsPerPoint(float pixelsPerPoint);
    [[nodiscard]] double tempoRatio() const noexcept
    {
        return m_tempoRatio.load(std::memory_order_relaxed);
    }
    [[nodiscard]] double effectivePixelsPerSecond() const noexcept;
    [[nodiscard]] QColor backgroundColor() const noexcept { return m_backgroundColor; }
    void setBackgroundColor(const QColor& color);
    [[nodiscard]] int renderStyle() const noexcept
    {
        return static_cast<int>(m_renderStyle.load(std::memory_order_relaxed));
    }
    void setRenderStyle(int style);
    [[nodiscard]] double playheadPosition() const noexcept
    {
        return m_playheadPosition.load(std::memory_order_relaxed);
    }
    void setPlayheadPosition(double position);
    [[nodiscard]] bool rasterWorkEnabled() const noexcept { return m_rasterWorkEnabled; }
    void setRasterWorkEnabled(bool enabled);
    [[nodiscard]] bool slipPreview() const noexcept { return m_slipPreview; }
    void setSlipPreview(bool enabled);
    [[nodiscard]] bool clipUpperHalf() const noexcept { return m_clipUpperHalf; }
    void setClipUpperHalf(bool enabled);
    [[nodiscard]] bool contentReady() const noexcept
    {
        return m_contentReady.load(std::memory_order_acquire);
    }
    Q_INVOKABLE double screenDeltaToSeconds(double screenDelta) const noexcept;
    Q_INVOKABLE double timelineSecondsAtX(double screenX,
                                          double playheadSeconds) const noexcept;

    Q_INVOKABLE void zoomIn();
    Q_INVOKABLE void zoomOut();
    // Playback calls this once per frame. It only schedules a scene-graph sync;
    // stable waveform geometry remains untouched.
    Q_INVOKABLE void requestUpdate();
    // Layout/overlay changes explicitly invalidate the guarded render window.
    Q_INVOKABLE void invalidateGeometry();
    Q_INVOKABLE QVariantList beatLabels() const;
    Q_INVOKABLE QVariantMap renderStats() const;
    Q_INVOKABLE void resetRenderStats();

signals:
    void numberedCuesChanged();
    void engineChanged();
    void pixelsPerPointChanged();
    void tempoRatioChanged();
    void effectivePixelsPerSecondChanged();
    void backgroundColorChanged();
    void renderStyleChanged();
    void playheadPositionChanged();
    void rasterWorkEnabledChanged();
    void slipPreviewChanged();
    void clipUpperHalfChanged();
    void contentReadyChanged();

protected:
    void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
    QSGNode* updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*) override;

private slots:
    void onTrackLoaded();
    void onTrackEjected();
    void onDataUpdated();
    void onLoopUpdated();
    void onOverlayUpdated();
    void onTimelineScaleChanged();

private:
    bool m_numberedCues = false;
    static float clampZoom(float pixelsPerPoint);

    QPointer<DjEngine> m_engine;
    QTimer* m_dataUpdateThrottle = nullptr;
    QTimer* m_resizeThrottle = nullptr;
    // Set when a progressive publication arrived while the throttle window was
    // still open, so the trailing edge knows it has work to repaint.
    bool m_pendingDataUpdate = false;
    bool m_resizeDeferred = false;
    std::unique_ptr<waveform_render::WaveformTileRasterizer> m_tileRasterizer;
    std::atomic<bool> m_tilesReady{false};
    std::atomic<bool> m_tileUpdateQueued{false};
    std::atomic<bool> m_contentReady{false};
    std::atomic<double> m_samplesPerPixel{0.0};
    std::atomic<bool> m_pcmRetryQueued{false};
    std::atomic<int> m_pcmTiles{0};
    bool m_forceRebuild = true;
    bool m_rasterWorkEnabled = true;
    bool m_slipPreview = false;
    float m_pixelsPerPoint = 0.22f;
    std::atomic<double> m_playheadPosition{0.5};
    bool m_clipUpperHalf = false;
    // Scene-graph scale belongs to this waveform instance. Keeping a local
    // snapshot prevents another deck's engine state (or a render-thread read
    // during its update) from leaking into this item's horizontal scale.
    std::atomic<double> m_tempoRatio{1.0};
    QColor m_backgroundColor{16, 17, 20};
    std::atomic<std::uint8_t> m_renderStyle{
        static_cast<std::uint8_t>(waveform_visual::kDefaultRenderStyle)};
    std::optional<waveform::WaveformDemand> m_lastPublishedDemand;

    void publishViewportDemand();
    void refreshStemOverlay();
    // GUI-thread owned; the render thread reads it only during sync.
    std::shared_ptr<const brockdj::stems::StemWaveformOverlay> m_stemOverlay;
    StemWaveformAnimator* m_stemAnimator = nullptr;
    // Polls envelope progress (e.g. after a cache hit) while stems are muted.
    QTimer* m_stemOverlayPoll = nullptr;
    [[nodiscard]] double currentPlayheadSeconds() const noexcept;
    void scheduleTileUpdate() noexcept;
    void markContentReady() noexcept;

    mutable std::atomic<double> m_lastPlayheadSec{0.0};
    mutable std::atomic<double> m_lastPixelsPerSecond{1.0};
    mutable std::atomic<double> m_lastRenderedWidth{0.0};
    // Scale the last frame's tiles were cut at, and the scale they were drawn
    // at. Equal means pixel-exact; see renderStats()/rasterScaleStretch.
    std::atomic<double> m_lastRasterScale{0.0};
    std::atomic<double> m_lastRasterDisplayScale{0.0};

    std::atomic<std::uint64_t> m_frameCount{0};
    std::atomic<std::uint64_t> m_geometryRebuildCount{0};
    std::atomic<std::uint64_t> m_transformUpdateCount{0};
    std::atomic<std::uint64_t> m_sceneGraphNodeCreationCount{0};
    std::atomic<std::uint64_t> m_lastRenderedLineCount{0};
    std::atomic<std::uint64_t> m_lastVisibleChunkCount{0};
    std::atomic<std::uint64_t> m_incompleteTileRejectedCount{0};
    std::atomic<std::uint64_t> m_readyVisibleTileCount{0};
    std::atomic<std::uint64_t> m_missingVisibleTileCount{0};
    std::atomic<std::uint64_t> m_detailCoveragePermille{0};
    std::atomic<std::uint64_t> m_overviewFallbackFrameCount{0};
    // Frames where the coarse whole-track fallback was deliberately hidden
    // because the current zoom would have magnified it into fake detail.
    std::atomic<std::uint64_t> m_fallbackSuppressedFrameCount{0};
    std::atomic<std::uint64_t> m_viewGeneration{0};
    std::atomic<std::uint64_t> m_trackGeneration{0};
    std::atomic<std::uint64_t> m_zoomTransitionCount{0};
    std::atomic<std::uint64_t> m_staleZoomTilesRejected{0};
    std::atomic<std::uint64_t> m_textureUploadCount{0};
    std::atomic<std::uint64_t> m_textureReplacementCount{0};
    std::atomic<std::uint64_t> m_textureUploadBytes{0};
    std::atomic<std::uint64_t> m_estimatedGpuTextureBytes{0};
    std::atomic<std::uint64_t> m_worstGeometryBuildUsec{0};
    // Whole-updatePaintNode cost and the store-snapshot acquisition inside it.
    // The snapshot figure is the direct read-out of render-thread lock
    // contention: it used to queue behind progressive chunk staging on the
    // coarse TrackData mutex, which is what stalled the UI while scratching.
    std::atomic<std::uint64_t> m_worstPaintNodeUsec{0};
    std::atomic<std::uint64_t> m_worstSnapshotAcquireUsec{0};
    std::atomic<std::uint64_t> m_deferredResizeFrameCount{0};
    std::atomic<std::uint64_t> m_deferredTextureUploadCount{0};
    std::atomic<std::uint64_t> m_textureUploadBudgetBytes{0};
    std::atomic<std::uint64_t> m_textureUploadBudgetIncreases{0};
    std::uint64_t m_textureUploadBudgetBytesPerFrame = 0;
    unsigned int m_underusedTextureBudgetFrames = 0;

    // Keep the item clamp identical to WaveformZoomController::kMinimum.
    static constexpr float kMinimumZoom = 0.0056f;
    static constexpr float kMaximumZoom = 80.0f;
    static constexpr float kZoomFactor = 1.15f;
};
