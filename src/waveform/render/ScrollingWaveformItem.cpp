#include "ScrollingWaveformItem.h"
#include <QFile>
#include <QTextStream>
#include "CueBadge.h"
#include "deck/PhraseCounter.h"
#include "domain/DomainTypes.h"

#include "stems/StemWaveformOverlay.h"
#include "StemWaveformAnimator.h"
#include "StemWaveformTextureNode.h"

#include "TrackData.h"
#include "audio/cache/AudioPageCache.h"
#include "audio/DeckChannelProcessor.h"
#include "app/UiPreferences.h"
#include "WaveformRenderMath.h"
#include "WaveformMotion.h"
#include "WaveformTileRasterizer.h"
#include "waveform/WaveformLineStore.h"

#include <QColor>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QImage>
#include <QMatrix4x4>
#include <QMetaObject>
#include <QPainter>
#include <QQuickWindow>
#include <QScreen>
#include <QVarLengthArray>
#include <QSGClipNode>
#include <QSGGeometry>
#include <QSGGeometryNode>
#include <QSGSimpleTextureNode>
#include <QSGTexture>
#include <QSGTransformNode>
#include <QSGVertexColorMaterial>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <optional>
#include <vector>

namespace {

bool waveformCompareLoggingEnabled()
{
    static const bool enabled = [] {
        bool ok = false;
        const int value = qEnvironmentVariableIntValue(
            "BROCKDJ_WAVEFORM_COMPARE_LOG", &ok);
        return ok && value != 0;
    }();
    return enabled;
}

const char* chunkStateName(WaveformChunkState state)
{
    switch (state) {
    case WaveformChunkState::Missing:
        return "Missing";
    case WaveformChunkState::Loading:
        return "Loading";
    case WaveformChunkState::PreviewReady:
        return "PreviewReady";
    case WaveformChunkState::FinalReady:
        return "FinalReady";
    }
    return "Unknown";
}

void logDesktopWaveformComparison(const WaveformLineStoreSnapshot& snapshot,
                                  std::uint8_t lodLevel,
                                  std::uint32_t sourceBegin,
                                  std::uint32_t sourceEnd,
                                  std::uint32_t physicalWidth,
                                  std::uint64_t generatedColumns,
                                  std::uint64_t missingVisibleTiles,
                                  bool fallbackVisible,
                                  double playheadLine)
{
    if (!waveformCompareLoggingEnabled())
        return;
    static qint64 lastLogMs = 0;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (nowMs - lastLogMs < 700)
        return;
    lastLogMs = nowMs;

    const auto playheadIndex = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
        static_cast<std::int64_t>(std::llround(playheadLine)),
        0, static_cast<std::int64_t>(snapshot.totalLineCount - 1)));
    const auto chunkIndex = snapshot.chunkSize == 0
        ? 0u : playheadIndex / snapshot.chunkSize;
    const auto chunk = snapshot.chunkAt(chunkIndex);
    const auto chunkState = chunk ? chunk->state : WaveformChunkState::Missing;
    const char* source = (fallbackVisible && missingVisibleTiles > 0)
        ? "overview-fallback"
        : (missingVisibleTiles > 0 ? "detail-incomplete" : "detail");

    qInfo().nospace()
        << "[WaveformCompare][Desktop] source=" << source
        << " chunk=" << chunkIndex
        << " state=" << chunkStateName(chunkState)
        << " lod=" << static_cast<int>(lodLevel)
        << " sourceLineRange=[" << sourceBegin << "," << sourceEnd << ")"
        << " outputPhysicalWidth=" << physicalWidth
        << " generatedColumns=" << generatedColumns
        << " trackGeneration=" << snapshot.trackGeneration
        << " dataGeneration=" << snapshot.dataGeneration;
}

constexpr std::size_t kWaveformNodePoolSize
    = waveform_render::kWaveformTilePoolSize;
constexpr std::size_t kCueLabelNodePoolSize = 9;
constexpr std::size_t kDownbeatLabelNodePoolSize = 48;
constexpr double kDownbeatTickGap = 8.0;

double downbeatLabelGap(double width)
{
    return std::max(48.0, width * 2.5 / (kDownbeatLabelNodePoolSize - 1));
}
constexpr std::uint64_t kDefaultTextureUploadBudgetBytesPerFrame =
    2ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaximumTextureUploadBudgetBytesPerFrame =
    8ull * 1024ull * 1024ull;
constexpr std::uint64_t kTextureUploadBudgetStepBytesPerFrame =
    1ull * 1024ull * 1024ull;
constexpr int kVerticesPerFeatheredLine = 18;
constexpr float kCueBadgeHeight = 16.0f;

std::uint64_t textureUploadBudgetFromEnv(const char* variable,
                                         std::uint64_t fallbackBytes,
                                         std::uint64_t minimumBytes,
                                         std::uint64_t maximumBytes)
{
    bool ok = false;
    const int mib = qEnvironmentVariableIntValue(variable, &ok);
    if (!ok || mib <= 0)
        return fallbackBytes;
    const auto bytes = static_cast<std::uint64_t>(mib) * 1024ull * 1024ull;
    return std::clamp<std::uint64_t>(bytes, minimumBytes, maximumBytes);
}

std::uint64_t initialTextureUploadBudgetBytesPerFrame() noexcept
{
    static const auto budget = textureUploadBudgetFromEnv(
        "BROCKDJ_WAVEFORM_UPLOAD_BUDGET_MB",
        kDefaultTextureUploadBudgetBytesPerFrame,
        1ull * 1024ull * 1024ull,
        kMaximumTextureUploadBudgetBytesPerFrame);
    return budget;
}

std::uint64_t maximumTextureUploadBudgetBytesPerFrame() noexcept
{
    static const auto budget = textureUploadBudgetFromEnv(
        "BROCKDJ_WAVEFORM_UPLOAD_BUDGET_MAX_MB",
        kMaximumTextureUploadBudgetBytesPerFrame,
        initialTextureUploadBudgetBytesPerFrame(),
        32ull * 1024ull * 1024ull);
    return budget;
}

int progressiveDataUpdateIntervalMs() noexcept
{
    bool ok = false;
    const int configured = qEnvironmentVariableIntValue(
        "BROCKDJ_WAVEFORM_PROGRESSIVE_UPDATE_MS", &ok);
    return std::clamp(ok ? configured : 33, 16, 250);
}

QSGGeometryNode* makeLineNode(QSGNode* parent)
{
    auto* geometry = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
    // Backend line primitives can be rasterised as one or two pixels depending
    // on the graphics API and DPR. Explicit triangles give us an exact
    // one-physical-pixel rectangle on every backend.
    geometry->setDrawingMode(QSGGeometry::DrawTriangles);

    auto* material = new QSGVertexColorMaterial();
    material->setFlag(QSGMaterial::Blending, true);

    auto* node = new QSGGeometryNode();
    node->setGeometry(geometry);
    node->setFlag(QSGNode::OwnsGeometry, true);
    node->setMaterial(material);
    node->setFlag(QSGNode::OwnsMaterial, true);
    parent->appendChildNode(node);
    return node;
}

QSGGeometryNode* makeTriangleNode(QSGNode* parent)
{
    auto* geometry = new QSGGeometry(QSGGeometry::defaultAttributes_ColoredPoint2D(), 0);
    geometry->setDrawingMode(QSGGeometry::DrawTriangleStrip);

    auto* material = new QSGVertexColorMaterial();
    material->setFlag(QSGMaterial::Blending, true);

    auto* node = new QSGGeometryNode();
    node->setGeometry(geometry);
    node->setFlag(QSGNode::OwnsGeometry, true);
    node->setMaterial(material);
    node->setFlag(QSGNode::OwnsMaterial, true);
    parent->appendChildNode(node);
    return node;
}

QSGSimpleTextureNode* makeWaveformTextureNode()
{
    auto* node = new QSGSimpleTextureNode();
    node->setOwnsTexture(true);
    // The texture now contains one aggregate per physical display column.
    // Linear sampling makes fractional translation interpolate neighbouring
    // audio columns with constant coverage instead of snapping the texture at
    // whole pixels. There is no alternating empty-column carrier to blur.
    node->setFiltering(QSGTexture::Linear);
    return node;
}

QSGSimpleTextureNode* assignTextureNode(QSGSimpleTextureNode*& node,
                                        QSGTexture* texture,
                                        QSGNode* parent,
                                        QSGNode* insertBefore)
{
    if (node) {
        auto* previousTexture = node->texture();
        node->setOwnsTexture(false);
        node->setTexture(texture);
        delete previousTexture;
        node->setOwnsTexture(true);
        return node;
    }
    node = makeWaveformTextureNode();
    // QSGSimpleTextureNode must have a valid texture before it becomes part of
    // the scene graph. Vulkan's opaque-material batcher dereferences it while
    // sorting, even when the target rectangle is empty.
    node->setTexture(texture);
    if (insertBefore)
        parent->insertChildNodeBefore(node, insertBefore);
    else
        parent->appendChildNode(node);
    return node;
}

void clearGeometry(QSGGeometryNode* node)
{
    if (node->geometry()->vertexCount() == 0)
        return;
    node->geometry()->allocate(0);
    node->markDirty(QSGNode::DirtyGeometry);
}

template<typename Node>
void clearWaveformTexture(Node* node)
{
    if (node)
        node->setRect({});
}

template<typename Node>
void destroyTextureNode(QSGNode* parent, Node*& node)
{
    if (!node)
        return;
    parent->removeChildNode(node);
    delete node;
    node = nullptr;
}

struct MarkerLine {
    double linePosition = 0.0;
    QColor color;
    float top = 0.0f;
    float bottom = 0.0f;
    float physicalWidth = 1.0f;
    waveform_render::MainCueCaps caps{};
};

struct CueLabel {
    double linePosition = 0.0;
    QColor color;
    QString text;
    int number = 0;
    bool alignLeftOfMarker = false;
    double offset = 0;
    int nameWidth = 86;
    float softwareHeight = 0;
};

// This runs only on a tile miss during scene sync. Never wait for a decoder.
// Page leases are bounded by the guarded viewport and outlive deck eject.
// The rasterizer is joined before application shutdown releases the page cache.
std::shared_ptr<waveform_render::PcmWindow> pinWaveformWindow(
    AudioPageCache& cache, AudioCacheHandle handle,
    const waveform_render::RenderTileSpan& span, double samplesPerPixel,
    const std::array<float, 3>& eq, bool threeBand, bool& pending)
{
    const double rate = handle.sampleRate();
    const double warmup = threeBand || eq != std::array<float, 3>{} ? 0.025 * rate : 0.;
    const auto first = std::max<std::int64_t>(0, static_cast<std::int64_t>(
        std::floor((span.physicalBegin - 2) * samplesPerPixel - warmup)) - 1);
    const auto last = std::min<std::int64_t>(handle.lengthInSamples() - 1,
        static_cast<std::int64_t>(std::ceil((span.physicalEnd + 2) * samplesPerPixel)) + 1);
    if (last < first)
        return {};
    auto pages = std::make_shared<std::vector<AudioPageReadGuard>>();
    auto window = std::make_shared<waveform_render::PcmWindow>();
    window->owner = pages;
    window->rate = rate;
    window->channelCount = std::min(2, handle.channelCount());
    window->firstSample = first;
    bool complete = true;
    for (auto index = AudioPage::pageIndexForSample(first);
         index <= AudioPage::pageIndexForSample(last); ++index) {
        auto guard = cache.tryGetPage(handle, index);
        if (!guard) {
            // The page can become resident between the miss and the enqueue.
            pending |= cache.requestPage(handle, index, AudioCachePriority::Background);
            complete = false;
            continue;
        }
        const auto start = std::max(first, guard->firstSample);
        const auto stop = std::min(last + 1, guard->firstSample + guard->validSampleCount);
        if (stop <= start || guard->channelCount < window->channelCount)
            return {};
        for (int c = 0; c < window->channelCount; ++c)
            window->channels.emplace_back(guard->channelData(c) + (start - guard->firstSample),
                                          static_cast<std::size_t>(stop - start));
        pages->push_back(std::move(guard));
    }
    if (!complete)
        return {};
    if (eq != std::array<float, 3>{}) {
        MixerFilterBank bank;
        bank.setSnapshot(buildMixerCoefficientSnapshot({eq[0], eq[1], eq[2], 0}, rate, 0, 0));
        window->equalize = [bank](int channel, float sample) mutable {
            return bank.process(channel, sample, false);
        };
    }
    return window;
}

struct PreparedTileSlot {
    std::size_t poolIndex = 0;
    waveform_render::RenderTileSpan span;
    waveform_render::RenderTileKey key;
    std::shared_ptr<const waveform_render::RasterizedRenderTile> ready;
    bool alreadyDisplayed = false;
    bool queued = false;
    waveform_render::TileViewportPriority priority;
    std::shared_ptr<const waveform_render::PcmWindow> pcm;
};

void positionWaveformTile(waveform_render::StemWaveformTextureNode* node,
                          const waveform_render::RenderTileSpan& span,
                          double renderOriginLine,
                          double pixelsPerLine,
                          double rasterPhysicalPixelsPerLine,
                          double devicePixelRatio,
                          float height);

struct WaveformSceneNode final : QSGClipNode {
    WaveformSceneNode()
    {
        setIsRectangular(true);
        timeline = new QSGTransformNode();
        appendChildNode(timeline);
        // A zoom transition keeps this complete previous tile set underneath
        // the newly rasterized set. It prevents per-tile gaps while a rapid
        // wheel gesture changes the source-to-pixel mapping.
        zoomTransitionTimeline = new QSGTransformNode();
        timeline->appendChildNode(zoomTransitionTimeline);
        // Translucent overlays sit below the audio lines.
        loopFill = makeTriangleNode(timeline);
        // Created lazily once an immediate overview is ready. It remains below
        // every high-resolution tile and prevents transparent loading holes.
        regularBeats = makeLineNode(timeline);
        downbeats = makeLineNode(timeline);
        loopTab = makeTriangleNode(timeline);
        loopEdges = makeLineNode(timeline);
        cueLines = makeLineNode(timeline);
    }

    void beginZoomTransition()
    {
        if (zoomTransitionActive)
            return;

        for (std::size_t index = 0; index < waveformNodes.size(); ++index) {
            auto*& node = waveformNodes[index];
            if (!node || !waveformTileKeys[index])
                continue;
            timeline->removeChildNode(node);
            zoomTransitionTimeline->appendChildNode(node);
            zoomTransitionNodes[index] = node;
            zoomTransitionKeys[index] = waveformTileKeys[index];
            zoomTransitionTextureBytes[index] = waveformTextureBytes[index];
            node = nullptr;
            waveformTileKeys[index].reset();
            waveformRenderedLineCounts[index] = 0;
            waveformTextureBytes[index] = 0;
            zoomTransitionActive = true;
        }
    }

    void positionZoomTransition(double renderOriginLine,
                                double pixelsPerLine,
                                double devicePixelRatio,
                                float height,
                                std::uint32_t totalLineCount)
    {
        if (!zoomTransitionActive)
            return;
        for (std::size_t index = 0; index < zoomTransitionNodes.size(); ++index) {
            const auto& key = zoomTransitionKeys[index];
            if (!zoomTransitionNodes[index] || !key
                || key->physicalPixelsPerLineMicros == 0) {
                continue;
            }
            const double rasterScale = static_cast<double>(
                key->physicalPixelsPerLineMicros) / 1'000'000.0;
            const auto span = waveform_render::renderTileSpan(
                key->tileIndex, rasterScale, totalLineCount);
            positionWaveformTile(zoomTransitionNodes[index], span,
                                 renderOriginLine, pixelsPerLine,
                                 rasterScale, devicePixelRatio, height);
        }
    }

    void clearZoomTransition()
    {
        for (std::size_t index = 0; index < zoomTransitionNodes.size(); ++index) {
            destroyTextureNode(zoomTransitionTimeline, zoomTransitionNodes[index]);
            zoomTransitionKeys[index].reset();
            zoomTransitionTextureBytes[index] = 0;
        }
        zoomTransitionActive = false;
    }

    void clearAllGeometry()
    {
        clearZoomTransition();
        clearGeometry(loopFill);
        destroyTextureNode(timeline, fallbackNode);
        fallbackKey.reset();
        fallbackSource.reset();
        fallbackSamples.reset();
        fallbackVisible = false;
        fallbackTextureBytes = 0;
        viewKey.reset();
        for (std::size_t index = 0; index < waveformNodes.size(); ++index) {
            destroyTextureNode(timeline, waveformNodes[index]);
            waveformTileKeys[index].reset();
            waveformRenderedLineCounts[index] = 0;
            waveformTextureBytes[index] = 0;
        }
        clearGeometry(regularBeats);
        clearGeometry(downbeats);
        for (auto& label : downbeatLabels)
            destroyTextureNode(timeline, label);
        downbeatLabelTexts.fill(QString());
        downbeatLabelColors.fill(QColor());
        downbeatLabelRects.fill(QRectF());
        clearGeometry(loopEdges);
        clearGeometry(loopTab);
        destroyTextureNode(timeline, loopLabel);
        loopLabelRect = {};
        clearGeometry(cueLines);
        for (auto* label : cueLabels) {
            if (label)
                label->setRect({});
        }
        // The hidden node keeps its old texture until reused; clear the
        // content cache too, or a coincidental text/colour match on the next
        // track would skip repainting and reveal stale content.
        cueLabelTexts.fill(QString());
        cueLabelColors.fill(QColor());
        cueLabelRects.fill(QRectF());
        loopVisible = false;
        loopInLine = std::numeric_limits<double>::quiet_NaN();
        loopOutLine = std::numeric_limits<double>::quiet_NaN();
        loopAppearance = -1;
    }

    QSGTransformNode* timeline = nullptr;
    QSGTransformNode* zoomTransitionTimeline = nullptr;
    QSGGeometryNode* loopFill = nullptr;
    QSGSimpleTextureNode* fallbackNode = nullptr;
    std::array<waveform_render::StemWaveformTextureNode*, kWaveformNodePoolSize> waveformNodes{};
    std::array<waveform_render::StemWaveformTextureNode*, kWaveformNodePoolSize> zoomTransitionNodes{};
    QSGGeometryNode* regularBeats = nullptr;
    QSGGeometryNode* downbeats = nullptr;
    std::array<QSGSimpleTextureNode*, kDownbeatLabelNodePoolSize> downbeatLabels{};
    // Last-painted content per label slot, so a rebase that leaves a badge's
    // text/colour unchanged can reposition it instead of repainting and
    // re-uploading its GPU texture (see replaceCueLabelNode /
    // updateTimelineBadge).
    std::array<QString, kDownbeatLabelNodePoolSize> downbeatLabelTexts{};
    std::array<QColor, kDownbeatLabelNodePoolSize> downbeatLabelColors{};
    // Local rectangles move with the shared sub-pixel timeline transform.
    std::array<QRectF, kDownbeatLabelNodePoolSize> downbeatLabelRects{};
    std::array<qreal, kDownbeatLabelNodePoolSize> downbeatLabelDprs{};
    QSGGeometryNode* loopEdges = nullptr;
    QSGGeometryNode* loopTab = nullptr;
    QSGSimpleTextureNode* loopLabel = nullptr;
    QString loopLabelText;
    QColor loopLabelColor;
    QRectF loopLabelRect;
    qreal loopLabelDpr = 0.0;
    QSGGeometryNode* cueLines = nullptr;
    std::array<QSGSimpleTextureNode*, kCueLabelNodePoolSize> cueLabels{};
    std::array<QString, kCueLabelNodePoolSize> cueLabelTexts{};
    std::array<QColor, kCueLabelNodePoolSize> cueLabelColors{};
    std::array<QRectF, kCueLabelNodePoolSize> cueLabelRects{};
    std::array<std::optional<waveform_render::RenderTileKey>,
               kWaveformNodePoolSize> waveformTileKeys{};
    std::array<std::uint64_t, kWaveformNodePoolSize> waveformRenderedLineCounts{};
    std::array<std::uint64_t, kWaveformNodePoolSize> waveformTextureBytes{};
    std::array<std::optional<waveform_render::RenderTileKey>,
               kWaveformNodePoolSize> zoomTransitionKeys{};
    std::array<std::uint64_t, kWaveformNodePoolSize> zoomTransitionTextureBytes{};
    std::optional<waveform_render::OverviewRenderKey> fallbackKey;
    decltype(std::declval<TrackData>().getOverviewRgbSnapshot()) fallbackSource;
    std::shared_ptr<const std::vector<waveform_render::OverviewSample>> fallbackSamples;
    std::optional<waveform_render::WaveformViewKey> viewKey;
    // Whether the coarse fallback currently occupies a non-empty rect. It is
    // hidden whenever the zoom would magnify it past the point of being
    // honest context (see kMaximumFallbackOverviewMagnification), so the
    // transition back to visible has to reposition it for the current origin.
    bool fallbackVisible = false;
    std::uint64_t fallbackTextureBytes = 0;
    std::uint64_t viewGeneration = 0;
    bool zoomTransitionActive = false;

    waveform_render::WaveformMotion motion;
    std::shared_ptr<const brockdj::stems::StemWaveformOverlay> appliedOverlay;
    QColor appliedBackground;
    bool hasWindow = false;
    std::uint64_t trackGeneration = 0;
    std::uint64_t dataGeneration = 0;
    std::uint64_t stemRevision = 0;
    std::int64_t windowStartLine = 0;
    std::int64_t windowEndLine = 0;
    int direction = 0;
    double innerStartLine = 0.0;
    double innerEndLine = 0.0;
    double renderOriginLine = 0.0;
    double pixelsPerLine = 0.0;
    double rasterScale = 0.0;
    waveform_render::RasterScaleTracker rasterScaleTracker;
    double devicePixelRatio = 1.0;
    double playheadPosition = 0.5;
    QSizeF renderedSize;
    QRectF clipBounds;
    bool loopVisible = false;
    double loopInLine = std::numeric_limits<double>::quiet_NaN();
    double loopOutLine = std::numeric_limits<double>::quiet_NaN();
    int loopAppearance = -1;
};

void setPremultipliedVertex(QSGGeometry::ColoredPoint2D& vertex,
                            float x,
                            float y,
                            uchar red,
                            uchar green,
                            uchar blue,
                            uchar alpha)
{
    const auto premultiply = [alpha](uchar channel) {
        return static_cast<uchar>((static_cast<unsigned int>(channel) * alpha + 127u) / 255u);
    };
    vertex.set(x, y, premultiply(red), premultiply(green), premultiply(blue), alpha);
}

void writeSolidQuad(QSGGeometry::ColoredPoint2D* vertices,
                    int& out,
                    float left,
                    float right,
                    float top,
                    float bottom,
                    uchar red,
                    uchar green,
                    uchar blue,
                    uchar leftAlpha,
                    uchar rightAlpha)
{
    setPremultipliedVertex(vertices[out++], left, top, red, green, blue, leftAlpha);
    setPremultipliedVertex(vertices[out++], right, top, red, green, blue, rightAlpha);
    setPremultipliedVertex(vertices[out++], left, bottom, red, green, blue, leftAlpha);
    setPremultipliedVertex(vertices[out++], left, bottom, red, green, blue, leftAlpha);
    setPremultipliedVertex(vertices[out++], right, top, red, green, blue, rightAlpha);
    setPremultipliedVertex(vertices[out++], right, bottom, red, green, blue, rightAlpha);
}

void writeFeatheredVerticalLine(QSGGeometry::ColoredPoint2D* vertices,
                                int& out,
                                float x,
                                float top,
                                float bottom,
                                float corePhysicalWidth,
                                double devicePixelRatio,
                                uchar red,
                                uchar green,
                                uchar blue,
                                uchar alpha)
{
    const auto edges = waveform_render::markerLineEdges(
        x, corePhysicalWidth, devicePixelRatio);
    const auto outerLeft = static_cast<float>(edges.outerLeft);
    const auto innerLeft = static_cast<float>(edges.innerLeft);
    const auto innerRight = static_cast<float>(edges.innerRight);
    const auto outerRight = static_cast<float>(edges.outerRight);
    writeSolidQuad(vertices, out, outerLeft, innerLeft, top, bottom,
                   red, green, blue, 0, alpha);
    // A one-pixel line is a pure tent; keep the vertex count fixed anyway.
    writeSolidQuad(vertices, out, innerLeft, innerRight, top, bottom,
                   red, green, blue, alpha, alpha);
    writeSolidQuad(vertices, out, innerRight, outerRight, top, bottom,
                   red, green, blue, alpha, 0);
}

void writeMarkerGeometry(QSGGeometryNode* node,
                         const MarkerLine* lines,
                         std::size_t lineCount,
                         double originLine,
                         double pixelsPerLine,
                         double devicePixelRatio)
{
    auto* geometry = node->geometry();
    const auto hasCaps = [](const MarkerLine& marker) { return marker.caps.top.halfWidth > 0.0f; };
    std::size_t cappedLineCount = 0;
    for (std::size_t i = 0; i < lineCount; ++i)
        cappedLineCount += hasCaps(lines[i]);
    geometry->allocate(static_cast<int>(lineCount * kVerticesPerFeatheredLine
                                        + cappedLineCount * 6));
    auto* vertices = geometry->vertexDataAsColoredPoint2D();
    int out = 0;
    for (std::size_t lineIndex = 0; lineIndex < lineCount; ++lineIndex) {
        const auto& marker = lines[lineIndex];
        const float x = static_cast<float>(waveform_render::snappedTimelineX(
            marker.linePosition, originLine, pixelsPerLine, devicePixelRatio));
        const uchar r = static_cast<uchar>(marker.color.red());
        const uchar g = static_cast<uchar>(marker.color.green());
        const uchar b = static_cast<uchar>(marker.color.blue());
        const uchar a = static_cast<uchar>(marker.color.alpha());
        const bool capped = hasCaps(marker);
        writeFeatheredVerticalLine(vertices, out, x, capped ? marker.caps.top.tip : marker.top,
                                   capped ? marker.caps.bottom.tip : marker.bottom,
                                   marker.physicalWidth, devicePixelRatio,
                                   r, g, b, a);
        if (capped) {
            const auto writeCap = [&](const waveform_render::CueCap& cap) {
                setPremultipliedVertex(vertices[out++], x - cap.halfWidth, cap.base, r, g, b, a);
                setPremultipliedVertex(vertices[out++], x + cap.halfWidth, cap.base, r, g, b, a);
                setPremultipliedVertex(vertices[out++], x, cap.tip, r, g, b, a);
            };
            writeCap(marker.caps.top);
            writeCap(marker.caps.bottom);
        }
    }
    node->markDirty(QSGNode::DirtyGeometry);
}

void writeMarkerGeometry(QSGGeometryNode* node,
                         const std::vector<MarkerLine>& lines,
                         double originLine,
                         double pixelsPerLine,
                         double devicePixelRatio)
{
    writeMarkerGeometry(node, lines.data(), lines.size(), originLine,
                        pixelsPerLine, devicePixelRatio);
}

QSGSimpleTextureNode* replaceCueLabelNode(QSGSimpleTextureNode* previous,
                                          QSGNode* parent,
                                          const CueLabel& label,
                                          QQuickWindow* window,
                                          double originLine,
                                          double pixelsPerLine,
                                          double devicePixelRatio,
                                          QString& cachedText,
                                          QColor& cachedColor,
                                          QRectF& localRect)
{
    if (!window) {
        if (previous)
            previous->setRect({});
        localRect = {};
        return previous;
    }

    const bool numbered = label.number > 0;
    const qreal badgeHeight = numbered ? 18 : kCueBadgeHeight;
    QFont font;
    font.setBold(true);
    font.setPixelSize(numbered ? 11 : 9);
    const QFontMetrics metrics(font);
    const QString text = metrics.elidedText(label.text, Qt::ElideRight, label.nameWidth);
    QString cacheKey = numbered ? QString::number(label.number) + ":" + text : text;
    // The Qt software scene graph skips custom vertex-colour geometry.
    // Include the pointer in the same cached image on that backend only.
    const bool softwareMarker = label.softwareHeight > 0;
    const qreal markerInset = softwareMarker ? 7 + label.offset : 0;
    if (softwareMarker)
        cacheKey += QStringLiteral("/%1/%2").arg(label.softwareHeight).arg(markerInset);
    const qreal badgeWidth = numbered
        ? badgeHeight + (text.isEmpty() ? 0 : metrics.horizontalAdvance(text) + 10)
        : std::clamp<qreal>(metrics.horizontalAdvance(text) + 10, 22.0, 96.0);
    const double x = waveform_render::snappedTimelineX(
        label.linePosition, originLine, pixelsPerLine, devicePixelRatio);
    const auto left = [&](qreal width) {
        if (numbered)
            return x + label.offset - markerInset;
        return label.alignLeftOfMarker ? x - width - 7 : x - width * 0.5;
    };

    // Repositioning is one setRect() call; repainting is a QImage fill plus
    // a fresh GPU texture upload. Hot cue badges keep the same text/colour
    // across most guard-window rebases (the cues themselves don't move), so
    // skip the repaint — and the texture churn that comes with it — when
    // nothing about the badge's appearance actually changed.
    if (previous && cachedText == cacheKey && cachedColor == label.color
        && !localRect.isEmpty()) {
        localRect.moveLeft(left(localRect.width()));
        previous->setRect(localRect);
        return previous;
    }

    const qreal dpr = std::max(1.0, devicePixelRatio);
    const QSize texels(static_cast<int>(std::ceil((badgeWidth + markerInset) * dpr)),
                       static_cast<int>(std::ceil(std::max<qreal>(badgeHeight, label.softwareHeight) * dpr)));
    // Display the texture 1:1 so it is never resampled across texels.
    const QSizeF texelExactSize(texels.width() / dpr, texels.height() / dpr);
    QImage image(texels, QImage::Format_RGBA8888_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    if (softwareMarker) {
        const auto caps = waveform_render::mainCueCaps(label.softwareHeight, 1.0f);
        painter.setBrush(label.color);
        painter.setPen(Qt::NoPen);
        for (const auto& cap : {caps.top, caps.bottom}) {
            const QPointF triangle[] = {{7 - cap.halfWidth, cap.base}, {7 + cap.halfWidth, cap.base},
                                        {7, cap.tip}};
            painter.drawPolygon(triangle, 3);
        }
        painter.setPen(QPen(label.color, 1.5));
        painter.drawLine(QPointF(7, caps.top.tip), QPointF(7, caps.bottom.tip));
        painter.translate(markerInset, 0);
    }
    if (numbered) {
        if (!text.isEmpty()) {
            painter.setBrush(QColor(20, 20, 23, 245));
            painter.setPen(QPen(label.color, 1));
            painter.drawRoundedRect(QRectF(0.5, 0.5, badgeWidth - 1, badgeHeight - 1), 3, 3);
            painter.setFont(font);
            painter.setPen(Qt::white);
            painter.drawText(QRectF(badgeHeight, 0, badgeWidth - badgeHeight, badgeHeight),
                             Qt::AlignCenter, text);
        }
        waveform_render::drawCueNumber(painter, QRectF(0, 0, badgeHeight, badgeHeight),
                                       label.color, label.number);
    } else {
        QColor fill = label.color.isValid() ? label.color : QColor(224, 64, 64);
        fill.setAlpha(245);
        painter.setBrush(fill);
        painter.setPen(QPen(QColor(0, 0, 0, 180), 1.0));
        painter.drawRoundedRect(QRectF(0.5, 0.5, badgeWidth - 1.0, badgeHeight - 1.0), 2.0, 2.0);
        const int brightness = (fill.red() * 299 + fill.green() * 587 + fill.blue() * 114) / 1000;
        painter.setPen(brightness < 145 ? QColor(248, 248, 248) : QColor(17, 17, 17));
        painter.setFont(font);
        painter.drawText(QRectF(2.0, 0.0, badgeWidth - 4.0, badgeHeight),
                         Qt::AlignCenter, text);
    }
    painter.end();

    auto* texture = window->createTextureFromImage(image);
    if (!texture) {
        clearWaveformTexture(previous);
        localRect = {};
        return previous;
    }
    auto* node = new QSGSimpleTextureNode();
    node->setTexture(texture);
    node->setOwnsTexture(true);
    node->setFiltering(QSGTexture::Linear);
    localRect = QRectF(QPointF(left(texelExactSize.width()), 0.0), texelExactSize);
    node->setRect(localRect);
    if (previous) {
        parent->removeChildNode(previous);
        delete previous;
    }
    parent->appendChildNode(node);
    cachedText = cacheKey;
    cachedColor = label.color;
    return node;
}

void updateTimelineBadge(QSGSimpleTextureNode*& node,
                               const CueLabel& label,
                               QQuickWindow* window,
                               QSGNode* parent,
                               QSGNode* insertBefore,
                               double originLine,
                               double pixelsPerLine,
                               double devicePixelRatio,
                               qreal verticalAnchor,
                               QString& cachedText,
                               QColor& cachedColor,
                               QRectF& localRect,
                               qreal& cachedDpr,
                               bool loopBadge = false)
{
    if (!window) {
        clearWaveformTexture(node);
        localRect = {};
        return;
    }

    const qreal dpr = std::max(1.0, devicePixelRatio);
    const double x = waveform_render::snappedTimelineX(
        label.linePosition, originLine, pixelsPerLine, devicePixelRatio);
    const auto positionText = [&] {
        if (loopBadge)
            localRect.moveTopLeft(QPointF(x, verticalAnchor));
        else
            localRect.moveBottomLeft(QPointF(
                waveform_render::downbeatNumberLeft(x, localRect.width(), dpr), verticalAnchor));
    };

    // Same reasoning as replaceCueLabelNode: a rebase often leaves every
    // visible bar number unchanged (e.g. a hot-cue edit invalidates
    // geometry without moving the window), so skip the repaint/texture
    // upload when this slot's bar number and colour are still the same.
    if (node && cachedText == label.text && cachedColor == label.color && cachedDpr == dpr
        && !localRect.isEmpty()) {
        positionText();
        node->setRect(localRect);
        return;
    }

    QFont font;
    font.setWeight(loopBadge ? QFont::Bold : QFont::Black);
    font.setPixelSize(loopBadge ? 10 : 13);
    const QFontMetrics metrics(font);
    const qreal badgeHeight = loopBadge ? 14.0 : metrics.height() + 2.0;
    const qreal badgeWidth = loopBadge
        ? std::clamp<qreal>(metrics.horizontalAdvance(label.text) + 8, 16.0, 96.0)
        : metrics.horizontalAdvance(label.text) + 4.0;
    const QSize texels(static_cast<int>(std::ceil(badgeWidth * dpr)),
                       static_cast<int>(std::ceil(badgeHeight * dpr)));
    QImage image(texels, QImage::Format_ARGB32_Premultiplied);
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);

    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setFont(font);
    painter.setPen(label.color);
    painter.drawText(QRectF(1.5, 0.0, badgeWidth - 3.0, badgeHeight),
                     Qt::AlignCenter, label.text);
    painter.end();

    auto* texture = window->createTextureFromImage(image);
    if (!texture) {
        clearWaveformTexture(node);
        localRect = {};
        return;
    }
    texture->setFiltering(QSGTexture::Linear);
    auto* textureNode = assignTextureNode(node, texture, parent, insertBefore);
    textureNode->setOwnsTexture(true);
    textureNode->setFiltering(QSGTexture::Linear);
    localRect.setSize(QSizeF(texels.width() / dpr, texels.height() / dpr));
    positionText();
    textureNode->setRect(localRect);
    cachedText = label.text;
    cachedColor = label.color;
    cachedDpr = dpr;
}

void positionWaveformTile(waveform_render::StemWaveformTextureNode* node,
                          const waveform_render::RenderTileSpan& span,
                          double renderOriginLine,
                          double pixelsPerLine,
                          double rasterPhysicalPixelsPerLine,
                          double devicePixelRatio,
                          float height)
{
    if (!node)
        return;
    const double dpr = std::max(1.0, devicePixelRatio);
    const double displayScale = std::max(pixelsPerLine * dpr, 1.0e-9);
    const double rasterScale = rasterPhysicalPixelsPerLine > 0.0
        ? rasterPhysicalPixelsPerLine
        : displayScale;
    // The texture sits on the ladder grid, so translate its physical bounds
    // back into line coordinates before laying it out at the exact on-screen
    // scale. Neighbouring tiles share a boundary value, so rounding both edges
    // keeps them seamless while preserving pixel-crisp strokes.
    const double lineBegin = static_cast<double>(span.physicalBegin) / rasterScale;
    const double lineEnd = static_cast<double>(span.physicalEnd) / rasterScale;
    const double originPhysical = std::round(renderOriginLine * displayScale);
    const double left = (std::round(lineBegin * displayScale) - originPhysical) / dpr;
    const double right = (std::round(lineEnd * displayScale) - originPhysical) / dpr;
    node->setRect(QRectF(left, 0.0, std::max(0.0, right - left), height));
    // A texture column that covers a whole number of physical pixels is drawn
    // with nearest sampling: the bars stay crisp and move in whole pixels.
    // Any other ratio (ladder cut while zooming) is interpolated.
    const double ratio = displayScale / rasterScale;
    const bool wholeMultiple = ratio >= 1.999 && std::abs(ratio - std::round(ratio)) < 1.0e-3;
    node->setFiltering(wholeMultiple ? QSGTexture::Nearest : QSGTexture::Linear);
}

struct TextureUpload final {
    std::uint64_t renderedColumns = 0;
    std::uint64_t bytes = 0;
    bool replaced = false;
};

std::optional<TextureUpload> uploadWaveformTile(
    waveform_render::StemWaveformTextureNode*& node,
    const waveform_render::RasterizedRenderTile& tile,
    double renderOriginLine,
    double pixelsPerLine,
    double rasterPhysicalPixelsPerLine,
    double devicePixelRatio,
    float height,
    QQuickWindow* window,
    QSGNode* parent,
    QSGNode* insertBefore)
{
    if (!window || tile.image.isNull())
        return std::nullopt;
    const bool replaced = node && node->texture();
    auto* texture = window->createTextureFromImage(tile.image);
    if (!texture)
        return std::nullopt;
    texture->setFiltering(QSGTexture::Linear);
    if (node) {
        auto* previousTexture = node->texture();
        node->setOwnsTexture(false);
        node->setTexture(texture);
        delete previousTexture;
    } else {
        node = new waveform_render::StemWaveformTextureNode(
            window->rendererInterface()->graphicsApi() != QSGRendererInterface::Software);
        node->setTexture(texture);
        if (insertBefore)
            parent->insertChildNodeBefore(node, insertBefore);
        else
            parent->appendChildNode(node);
    }
    auto* textureNode = node;
    textureNode->setOwnsTexture(true);
    textureNode->setSourceRect(QRectF(
        waveform_render::kRenderTileFilterGutterPhysicalPixels,
        0.0,
        tile.span.physicalWidth(),
        tile.image.height()));
    positionWaveformTile(textureNode, tile.span, renderOriginLine,
                         pixelsPerLine, rasterPhysicalPixelsPerLine,
                         devicePixelRatio, height);
    return TextureUpload{
        tile.renderedColumns,
        static_cast<std::uint64_t>(tile.image.sizeInBytes()),
        replaced};
}

void positionFallbackOverview(QSGSimpleTextureNode* node,
                              std::uint32_t sourceBegin,
                              std::uint32_t sourceEnd,
                              double renderOriginLine,
                              double pixelsPerLine,
                              double devicePixelRatio,
                              float height)
{
    if (!node)
        return;
    const double dpr = std::max(1.0, devicePixelRatio);
    const double physicalScale = pixelsPerLine * dpr;
    const double originPhysical = std::round(renderOriginLine * physicalScale);
    const double left = (std::round(
        static_cast<double>(sourceBegin) * physicalScale) - originPhysical) / dpr;
    const double right = (std::round(
        static_cast<double>(sourceEnd) * physicalScale) - originPhysical) / dpr;
    node->setRect(QRectF(left, 0.0, std::max(0.0, right - left), height));
}

std::optional<TextureUpload> uploadFallbackOverview(
    QSGSimpleTextureNode*& node,
    const waveform_render::RasterizedOverview& overview,
    double renderOriginLine,
    double pixelsPerLine,
    double devicePixelRatio,
    float height,
    QQuickWindow* window,
    QSGNode* parent,
    QSGNode* insertBefore)
{
    if (!window || overview.image.isNull())
        return std::nullopt;
    const bool replaced = node && node->texture();
    auto* texture = window->createTextureFromImage(overview.image);
    if (!texture)
        return std::nullopt;
    texture->setFiltering(QSGTexture::Linear);
    auto* textureNode = assignTextureNode(node, texture, parent, insertBefore);
    textureNode->setOwnsTexture(true);
    textureNode->setFiltering(QSGTexture::Linear);
    positionFallbackOverview(textureNode, overview.key.sourceBegin,
                             overview.key.sourceEnd, renderOriginLine,
                             pixelsPerLine, devicePixelRatio, height);
    return TextureUpload{
        0,
        static_cast<std::uint64_t>(overview.image.sizeInBytes()),
        replaced};
}

std::vector<TrackData::BeatMarker> visibleBeatGrid(const TrackData& trackData,
                                                   double leftSec,
                                                   double rightSec,
                                                   bool includeAdjacent = false)
{
    // Snapshot rather than getBeatGrid(): this runs on the render thread on
    // every guarded-window rebuild, and copying the whole marker vector under
    // the shared TrackData mutex was a per-rebuild stall during scratching.
    const auto gridSnapshot = trackData.getBeatGridSnapshot();
    const auto& grid = *gridSnapshot;
    if (!grid.empty()) {
        const auto first = std::lower_bound(grid.cbegin(), grid.cend(), leftSec,
            [](const TrackData::BeatMarker& marker, double second) {
                return marker.positionSec < second;
            });
        const auto last = std::upper_bound(first, grid.cend(), rightSec,
            [](double second, const TrackData::BeatMarker& marker) {
                return second < marker.positionSec;
            });
        std::vector<TrackData::BeatMarker> visible;
        if (leftSec < 0 && first == grid.cbegin()) {
            const double period = brockdj::phrase::countInPeriod(grid);
            if (period > 0) {
                const double start = std::max(leftSec, -TransportLimits::kPreRollSeconds);
                const double origin = grid.front().positionSec;
                const int firstBar = int(std::floor((start - origin) / (4 * period)));
                for (int bar = firstBar; bar < 0; ++bar) {
                    const double time = origin + bar * 4 * period;
                    if (time < start || time > rightSec) continue;
                    TrackData::BeatMarker marker;
                    marker.positionSec = time;
                    marker.isDownbeat = true;
                    marker.barIndex = bar;
                    marker.barNumber = bar + 1;
                    visible.push_back(marker);
                }
            }
        }
        visible.insert(visible.end(), includeAdjacent && first != grid.cbegin() ? std::prev(first) : first,
                       includeAdjacent && last != grid.cend() ? std::next(last) : last);
        return visible;
    }

    std::vector<TrackData::BeatMarker> fallback;
    const double bpm = trackData.getBpm();
    const double sampleRate = trackData.getSampleRate();
    if (bpm <= 0.0 || sampleRate <= 0.0)
        return fallback;

    const double firstBeatSec = static_cast<double>(trackData.getFirstBeatSample()) / sampleRate;
    const double beatPeriod = 60.0 / bpm;
    const int firstIndex = std::max(-10000,
        static_cast<int>(std::floor((leftSec - firstBeatSec) / beatPeriod)));
    const int lastIndex = std::min(10000000,
        static_cast<int>(std::ceil((rightSec - firstBeatSec) / beatPeriod)));
    fallback.reserve(static_cast<std::size_t>(std::max(0, lastIndex - firstIndex + 1)));
    for (int index = firstIndex; index <= lastIndex; ++index) {
        const int beatInBar = ((index % 4) + 4) % 4;
        TrackData::BeatMarker marker;
        marker.positionSec = firstBeatSec + static_cast<double>(index) * beatPeriod;
        marker.isDownbeat = beatInBar == 0;
        marker.beatInBar = beatInBar + 1;
        marker.barIndex = static_cast<int>(std::floor(static_cast<double>(index) / 4.0));
        marker.barNumber = marker.barIndex + 1;
        fallback.push_back(marker);
    }
    return fallback;
}

void updateWorst(std::atomic<std::uint64_t>& target, std::uint64_t value)
{
    auto previous = target.load(std::memory_order_relaxed);
    while (previous < value
           && !target.compare_exchange_weak(previous, value, std::memory_order_relaxed)) {
    }
}

} // namespace

float ScrollingWaveformItem::clampZoom(float pixelsPerPoint)
{
    if (!std::isfinite(pixelsPerPoint))
        return 0.22f;
    return std::clamp(pixelsPerPoint, kMinimumZoom, kMaximumZoom);
}

ScrollingWaveformItem::ScrollingWaveformItem(QQuickItem* parent)
    : QQuickItem(parent)
{
    connect(this, &ScrollingWaveformItem::numberedCuesChanged, this, &ScrollingWaveformItem::invalidateGeometry);
    setFlag(ItemHasContents, true);
    connect(this, &QQuickItem::visibleChanged, this, &ScrollingWaveformItem::requestUpdate);
    m_textureUploadBudgetBytesPerFrame = initialTextureUploadBudgetBytesPerFrame();
    m_textureUploadBudgetBytes.store(
        m_textureUploadBudgetBytesPerFrame, std::memory_order_relaxed);
    m_tileRasterizer = std::make_unique<waveform_render::WaveformTileRasterizer>(
        [this] { scheduleTileUpdate(); });
    m_stemAnimator = new StemWaveformAnimator(this, [this] {
        m_stemOverlay = m_stemAnimator->frame();
        update();
    });
    m_stemOverlayPoll = new QTimer(this);
    m_stemOverlayPoll->setInterval(250);
    connect(m_stemOverlayPoll, &QTimer::timeout,
            this, &ScrollingWaveformItem::refreshStemOverlay);
    m_dataUpdateThrottle = new QTimer(this);
    m_dataUpdateThrottle->setSingleShot(true);
    // The playhead itself is a VSync transform and stays at full frame rate.
    // Progressive analysis only changes the underlying geometry; rebuilding it
    // at 60 Hz competes with that transform and produces visible frame drops.
    // Progressive textures are informational while analysis is running. They
    // are coalesced to a lower rate than playback transforms so scene-graph
    // motion remains fluid even while many chunks are streaming in.
    m_dataUpdateThrottle->setInterval(progressiveDataUpdateIntervalMs());
    connect(m_dataUpdateThrottle, &QTimer::timeout, this, [this]() {
        // A progressive chunk changes only the audio-line nodes. Rebuilding
        // beat/cue geometry here made the one-pixel beatgrid lines blink while
        // the worker was publishing chunks.
        if (!m_pendingDataUpdate)
            return;
        m_pendingDataUpdate = false;
        update();
        // Keep coalescing for as long as chunks keep streaming in.
        m_dataUpdateThrottle->start();
    });
    m_resizeThrottle = new QTimer(this);
    m_resizeThrottle->setSingleShot(true);
    m_resizeThrottle->setInterval(120);
    connect(m_resizeThrottle, &QTimer::timeout, this, [this] {
        if (!m_resizeDeferred)
            return;
        m_resizeDeferred = false;
        publishViewportDemand();
        invalidateGeometry();
    });
}

ScrollingWaveformItem::~ScrollingWaveformItem()
{
    if (m_slipPreview && m_engine)
        m_engine->clearWaveformPreviewDemand();
    // Join the raster worker while this QObject is still alive, so no worker
    // can enqueue a scene update against a partially destroyed item.
    m_tileRasterizer.reset();
}

DjEngine* ScrollingWaveformItem::engine() const
{
    return m_engine;
}

void ScrollingWaveformItem::setEngine(DjEngine* engine)
{
    if (m_engine == engine)
        return;
    if (m_engine) {
        if (m_slipPreview)
            m_engine->clearWaveformPreviewDemand();
        disconnect(m_engine, nullptr, this, nullptr);
    }

    m_engine = engine;
    const double previousTempoRatio = m_tempoRatio.load(std::memory_order_relaxed);
    const double engineTempoRatio = m_engine ? m_engine->getTempoRatio() : 1.0;
    const double nextTempoRatio = std::isfinite(engineTempoRatio)
        ? engineTempoRatio : 1.0;
    m_tempoRatio.store(nextTempoRatio, std::memory_order_relaxed);
    if (m_engine) {
        const auto refreshEq = [this] {
            if (renderStyle() == static_cast<int>(waveform_visual::WaveformRenderStyle::EqColor))
                scheduleTileUpdate();
        };
        connect(m_engine, &DjEngine::eqLowChanged, this, refreshEq);
        connect(m_engine, &DjEngine::eqMidChanged, this, refreshEq);
        connect(m_engine, &DjEngine::eqHighChanged, this, refreshEq);
        connect(m_engine, &DjEngine::trackLoaded,
                this, &ScrollingWaveformItem::onTrackLoaded, Qt::UniqueConnection);
        connect(m_engine, &DjEngine::trackEjected,
                this, &ScrollingWaveformItem::onTrackEjected, Qt::UniqueConnection);
        connect(m_engine, &DjEngine::loopChanged,
                this, &ScrollingWaveformItem::onLoopUpdated, Qt::UniqueConnection);
        connect(m_engine, &DjEngine::hotCuesChanged,
                this, &ScrollingWaveformItem::onOverlayUpdated, Qt::UniqueConnection);
        connect(m_engine, &DjEngine::mainCueChanged,
                this, &ScrollingWaveformItem::onOverlayUpdated, Qt::UniqueConnection);
        connect(m_engine, &DjEngine::tempoChanged,
                this, &ScrollingWaveformItem::onTimelineScaleChanged,
                Qt::UniqueConnection);
        connect(m_engine, &DjEngine::playingChanged,
                this, [this] { publishViewportDemand(); });
        connect(m_engine, &DjEngine::scrubbingChanged,
                this, [this] { publishViewportDemand(); });
        connect(m_engine, &DjEngine::reverseChanged,
                this, [this] { publishViewportDemand(); });
        connect(m_engine, &DjEngine::stemGainsChanged,
                this, &ScrollingWaveformItem::refreshStemOverlay);
        connect(m_engine, &DjEngine::stemsStateChanged,
                this, &ScrollingWaveformItem::refreshStemOverlay);
        onTrackLoaded();
    } else {
        refreshStemOverlay();
    }

    emit engineChanged();
    if (!qFuzzyCompare(previousTempoRatio, nextTempoRatio))
        emit tempoRatioChanged();
    emit effectivePixelsPerSecondChanged();
    invalidateGeometry();
}

void ScrollingWaveformItem::setPixelsPerPoint(float pixelsPerPoint)
{
    pixelsPerPoint = clampZoom(pixelsPerPoint);
    if (qFuzzyCompare(m_pixelsPerPoint, pixelsPerPoint))
        return;
    m_pixelsPerPoint = pixelsPerPoint;
    emit pixelsPerPointChanged();
    emit effectivePixelsPerSecondChanged();
    publishViewportDemand();
    invalidateGeometry();
}

void ScrollingWaveformItem::setBackgroundColor(const QColor& color)
{
    if (!color.isValid() || m_backgroundColor == color)
        return;
    m_tileRasterizer->cancelPendingTiles();
    m_backgroundColor = color;
    emit backgroundColorChanged();
    invalidateGeometry();
}

void ScrollingWaveformItem::setRenderStyle(int style)
{
    const auto normalized = static_cast<std::uint8_t>(
        waveform_visual::normalizeStyle(style));
    if (m_renderStyle.exchange(normalized, std::memory_order_acq_rel)
        == normalized) {
        return;
    }
    // Do not clear the rasterizer: keys carry the style/revision, therefore a
    // switch back can reuse completed tiles.  Only obsolete queued work is
    // discarded; the visible viewport is requested again with the new key.
    m_tileRasterizer->cancelPendingTiles();
    emit renderStyleChanged();
    invalidateGeometry();
}

void ScrollingWaveformItem::setPlayheadPosition(double position)
{
    position = waveform_render::validatedPlayheadPosition(position);
    if (qFuzzyCompare(playheadPosition(), position))
        return;
    m_playheadPosition.store(position, std::memory_order_relaxed);
    emit playheadPositionChanged();
    publishViewportDemand();
    invalidateGeometry();
}

void ScrollingWaveformItem::setRasterWorkEnabled(bool enabled)
{
    if (m_rasterWorkEnabled == enabled)
        return;
    m_rasterWorkEnabled = enabled;
    m_tileRasterizer->setWorkEnabled(enabled);
    emit rasterWorkEnabledChanged();
    if (enabled)
        scheduleTileUpdate();
}

void ScrollingWaveformItem::setClipUpperHalf(bool enabled)
{
    if (m_clipUpperHalf == enabled)
        return;
    m_clipUpperHalf = enabled;
    emit clipUpperHalfChanged();
    invalidateGeometry();
}

void ScrollingWaveformItem::setSlipPreview(bool enabled)
{
    if (m_slipPreview == enabled)
        return;
    m_slipPreview = enabled;
    m_lastPublishedDemand.reset();
    if (!m_slipPreview && m_engine)
        m_engine->clearWaveformPreviewDemand();
    emit slipPreviewChanged();
    publishViewportDemand();
    invalidateGeometry();
}

double ScrollingWaveformItem::currentPlayheadSeconds() const noexcept
{
    const auto* currentEngine = m_engine.data();
    if (!currentEngine)
        return 0.0;
    return m_slipPreview ? currentEngine->getSlipPreviewPosition()
                         : currentEngine->getVisualPosition();
}

double ScrollingWaveformItem::effectivePixelsPerSecond() const noexcept
{
    const auto* currentEngine = m_engine.data();
    return currentEngine
        ? waveform_render::timelinePixelsPerSecond(
              m_pixelsPerPoint, currentEngine->waveformPointsPerSecond(),
              tempoRatio())
        : 0.0;
}

double ScrollingWaveformItem::screenDeltaToSeconds(double screenDelta) const noexcept
{
    return waveform_render::screenDeltaToTimelineSeconds(
        screenDelta, effectivePixelsPerSecond());
}

double ScrollingWaveformItem::timelineSecondsAtX(
    double screenX, double playheadSeconds) const noexcept
{
    const double dpr = window()
        ? std::max(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    return playheadSeconds + waveform_render::screenDeltaToTimelineSeconds(
        screenX - waveform_render::viewportPhysicalPixelCenter(width(), dpr, playheadPosition()),
        effectivePixelsPerSecond());
}

void ScrollingWaveformItem::requestUpdate()
{
    publishViewportDemand();
    update();
}

void ScrollingWaveformItem::scheduleTileUpdate() noexcept
{
    m_tilesReady.store(true, std::memory_order_release);
    bool expected = false;
    if (!m_tileUpdateQueued.compare_exchange_strong(
            expected, true, std::memory_order_acq_rel,
            std::memory_order_relaxed)) {
        return;
    }

    // Do not enqueue one GUI event per worker completion. One latest-state
    // scene sync consumes every tile that became ready before that frame; a
    // later completion schedules the next one after this flag is released.
    QMetaObject::invokeMethod(this, [this] {
        m_tileUpdateQueued.store(false, std::memory_order_release);
        if (m_tilesReady.load(std::memory_order_acquire))
            update();
    }, Qt::QueuedConnection);
}

void ScrollingWaveformItem::markContentReady() noexcept
{
    if (m_contentReady.exchange(true, std::memory_order_acq_rel))
        return;

    QMetaObject::invokeMethod(this, [this] {
        emit contentReadyChanged();
    }, Qt::QueuedConnection);
}

void ScrollingWaveformItem::publishViewportDemand()
{
    // Library and Performance can alternate between views of the same deck.
    if (!isVisible()) {
        m_lastPublishedDemand.reset();
        return;
    }
    auto* currentEngine = m_engine.data();
    auto* trackData = currentEngine ? currentEngine->getTrackData() : nullptr;
    const auto snapshot = trackData
        ? trackData->getWaveformLineStoreSnapshot() : nullptr;
    const double pps = effectivePixelsPerSecond();
    if (!currentEngine || !snapshot || snapshot->trackGeneration == 0
        || snapshot->linesPerSecond == 0 || !(pps > 0.0) || width() <= 0.0) {
        m_lastPublishedDemand.reset();
        return;
    }

    const double chunkDuration = static_cast<double>(snapshot->chunkSize)
        / static_cast<double>(snapshot->linesPerSecond);
    const double playhead = std::max(0.0, currentPlayheadSeconds());
    const auto demandChunk = chunkDuration > 0.0
        ? static_cast<std::int64_t>(std::floor(playhead / chunkDuration))
        : std::int64_t{0};
    const double physicalPixelsPerLine = pps
        / static_cast<double>(snapshot->linesPerSecond)
        * (window() ? std::max(1.0, window()->effectiveDevicePixelRatio()) : 1.0);
    auto demand = waveform::makeViewportDemand(
        playhead, width(), pps, currentEngine->isPlaying(),
        currentEngine->isReverse(), currentEngine->isScratchVisualActive(),
        WaveformZoomController::lodLevelForPhysicalPixels(
            physicalPixelsPerLine),
        snapshot->trackGeneration, playheadPosition());
    if (m_lastPublishedDemand) {
        const auto previousDemandChunk = chunkDuration > 0.0
            ? static_cast<std::int64_t>(std::floor(
                m_lastPublishedDemand->playheadSec / chunkDuration))
            : std::int64_t{0};
        auto configurationOnly = *m_lastPublishedDemand;
        configurationOnly.playheadSec = demand.playheadSec;
        if (previousDemandChunk == demandChunk
            && configurationOnly == demand) {
            return;
        }
    }
    m_lastPublishedDemand = demand;
    if (m_slipPreview)
        currentEngine->updateWaveformPreviewDemand(demand);
    else
        currentEngine->updateWaveformDemand(demand);
}

void ScrollingWaveformItem::zoomIn()
{
    setPixelsPerPoint(m_pixelsPerPoint * kZoomFactor);
}

void ScrollingWaveformItem::zoomOut()
{
    setPixelsPerPoint(m_pixelsPerPoint / kZoomFactor);
}

void ScrollingWaveformItem::invalidateGeometry()
{
    m_forceRebuild = true;
    update();
}

void ScrollingWaveformItem::geometryChange(const QRectF& newGeometry,
                                           const QRectF& oldGeometry)
{
    QQuickItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() != oldGeometry.size()) {
        m_resizeDeferred = true;
        m_resizeThrottle->start();
    }
}

void ScrollingWaveformItem::onTrackLoaded()
{
    if (m_engine && m_engine->getTrackData()) {
        auto* trackData = m_engine->getTrackData();
        connect(trackData, &TrackData::dataUpdated,
                this, &ScrollingWaveformItem::onDataUpdated, Qt::UniqueConnection);
        connect(trackData, &TrackData::rgbWaveformUpdated,
                this, &ScrollingWaveformItem::onDataUpdated, Qt::UniqueConnection);
        // This publication does not advance the canonical line generation.
        connect(trackData, &TrackData::peakMipUpdated,
                this, &ScrollingWaveformItem::scheduleTileUpdate, Qt::UniqueConnection);
        connect(trackData, &TrackData::overviewRgbUpdated,
                this, &ScrollingWaveformItem::onDataUpdated, Qt::UniqueConnection);
        connect(trackData, &TrackData::dataCleared,
                this, &ScrollingWaveformItem::onDataUpdated, Qt::UniqueConnection);
        connect(trackData, &TrackData::beatgridChanged,
                this, &ScrollingWaveformItem::onOverlayUpdated, Qt::UniqueConnection);
        connect(trackData, &TrackData::bpmAnalyzed,
                this, &ScrollingWaveformItem::onOverlayUpdated, Qt::UniqueConnection);
    }
    m_lastPublishedDemand.reset();
    publishViewportDemand();
    refreshStemOverlay();
    invalidateGeometry();
}

void ScrollingWaveformItem::onTrackEjected()
{
    if (m_engine && m_engine->getTrackData())
        disconnect(m_engine->getTrackData(), nullptr, this, nullptr);
    m_lastPublishedDemand.reset();
    refreshStemOverlay();
    invalidateGeometry();
}

void ScrollingWaveformItem::refreshStemOverlay()
{
    auto next = m_engine ? m_engine->stemWaveformOverlay() : nullptr;
    const bool polling = next && next->changesMix() && next->data
        && (!next->data->complete() || !next->data->envelopeComplete());
    if (polling != m_stemOverlayPoll->isActive()) {
        if (polling)
            m_stemOverlayPoll->start();
        else
            m_stemOverlayPoll->stop();
    }
    m_stemAnimator->setTarget(std::move(next));
}

void ScrollingWaveformItem::onDataUpdated()
{
    // Leading edge: the first result after an idle gap — which is exactly the
    // playhead chunk after a load or seek — paints on the next frame instead
    // of waiting out a throttle interval. Only the follow-up stream of
    // background chunks is coalesced to ~15 Hz, which is what the throttle
    // was actually meant to bound. Previously every publication, including
    // that first one, was delayed by a full interval.
    if (m_dataUpdateThrottle->isActive()) {
        m_pendingDataUpdate = true;
        return;
    }
    m_pendingDataUpdate = false;
    update();
    m_dataUpdateThrottle->start();
}

void ScrollingWaveformItem::onLoopUpdated()
{
    // Loop geometry is maintained independently below updatePaintNode's
    // guarded waveform window. A loop edit must not recreate audio, beatgrid,
    // or cue-label nodes.
    update();
}

void ScrollingWaveformItem::onOverlayUpdated()
{
    invalidateGeometry();
}

void ScrollingWaveformItem::onTimelineScaleChanged()
{
    const double engineTempoRatio = m_engine ? m_engine->getTempoRatio() : 1.0;
    const double nextTempoRatio = std::isfinite(engineTempoRatio)
        ? engineTempoRatio : 1.0;
    const double previousTempoRatio = m_tempoRatio.exchange(
        nextTempoRatio, std::memory_order_relaxed);
    if (!qFuzzyCompare(previousTempoRatio, nextTempoRatio))
        emit tempoRatioChanged();
    emit effectivePixelsPerSecondChanged();
    publishViewportDemand();
    invalidateGeometry();
}

QSGNode* ScrollingWaveformItem::updatePaintNode(QSGNode* oldNode, UpdatePaintNodeData*)
{
    const auto traceFrameStart = std::chrono::steady_clock::now();
    QElapsedTimer paintNodeTimer;
    paintNodeTimer.start();
    // Records the worst whole-sync cost on scope exit, including every early
    // return, so a stall cannot hide in a branch that skips the timer.
    const struct PaintNodeTimingScope final {
        QElapsedTimer& timer;
        std::atomic<std::uint64_t>& worst;
        ~PaintNodeTimingScope()
        {
            updateWorst(worst,
                        static_cast<std::uint64_t>(timer.nsecsElapsed() / 1000));
        }
    } paintNodeTiming{paintNodeTimer, m_worstPaintNodeUsec};

    auto* scene = static_cast<WaveformSceneNode*>(oldNode);
    if (!scene) {
        scene = new WaveformSceneNode();
        m_sceneGraphNodeCreationCount.fetch_add(
            2 + kWaveformNodePoolSize + kDownbeatLabelNodePoolSize + 5,
            std::memory_order_relaxed);
        m_forceRebuild = true;
    }

    const QRectF viewportBounds = boundingRect();
    if (scene->clipBounds != viewportBounds) {
        scene->setClipRect(viewportBounds);
        scene->clipBounds = viewportBounds;
        scene->markDirty(QSGNode::DirtyGeometry);
    }
    m_frameCount.fetch_add(1, std::memory_order_relaxed);

    // Keep moving the last layout while the clip follows the resize. Rebuild
    // size-dependent textures once the drag has been quiet for a short interval.
    const bool reuseLayout = m_resizeDeferred && scene->hasWindow;
    if (reuseLayout)
        m_deferredResizeFrameCount.fetch_add(1, std::memory_order_relaxed);
    const QRectF bounds = reuseLayout
        ? QRectF(viewportBounds.topLeft(), scene->renderedSize) : viewportBounds;

    DjEngine* engine = m_engine.data();
    TrackData* trackData = engine ? engine->getTrackData() : nullptr;
    QElapsedTimer snapshotTimer;
    snapshotTimer.start();
    const auto snapshot = trackData ? trackData->getWaveformLineStoreSnapshot() : nullptr;
    updateWorst(m_worstSnapshotAcquireUsec,
                static_cast<std::uint64_t>(snapshotTimer.nsecsElapsed() / 1000));
    if (!engine || !trackData || !snapshot || snapshot->totalLineCount == 0
        || !snapshot->chunks || bounds.width() <= 0.0 || bounds.height() <= 0.0) {
        m_tileRasterizer->setActiveTrackGeneration(0);
        if (scene->hasWindow || m_forceRebuild)
            scene->clearAllGeometry();
        scene->hasWindow = false;
        m_forceRebuild = false;
        m_trackGeneration.store(0, std::memory_order_relaxed);
        m_estimatedGpuTextureBytes.store(0, std::memory_order_relaxed);
        return scene;
    }
    m_tileRasterizer->setActiveTrackGeneration(snapshot->trackGeneration);
    m_trackGeneration.store(snapshot->trackGeneration, std::memory_order_relaxed);
    if (scene->hasWindow && scene->trackGeneration != snapshot->trackGeneration) {
        scene->clearAllGeometry();
        scene->hasWindow = false;
    }

    const double pixelsPerSecond = waveform_render::timelinePixelsPerSecond(
        m_pixelsPerPoint, engine->waveformPointsPerSecond(),
        tempoRatio());
    const double pixelsPerLine = pixelsPerSecond
        / static_cast<double>(snapshot->linesPerSecond);
    double playheadSec = currentPlayheadSeconds();
    const double rawPlayheadSec = playheadSec;
    double playbackRate = 0;
    double refreshHz = 0;
    const auto* clock = engine->displayPresentationClock();
    if (clock && !m_slipPreview && engine->isPlaying()
        && !engine->isScratchVisualActive() && !engine->fastSearchActive()) {
        const auto* screen = window() ? window()->screen() : nullptr;
        const double now = std::chrono::duration<double>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        if (!scene->hasWindow)
            scene->motion = {};
        const auto audio = clock->snapshot();
        playbackRate = audio.rate;
        refreshHz = screen ? screen->refreshRate() : 0.0;
        playheadSec = scene->motion.advance(playheadSec, now, refreshHz, audio);
    } else {
        scene->motion = {};
    }
    const double playheadLine = playheadSec * static_cast<double>(snapshot->linesPerSecond);
    const double dpr = window() ? std::max(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    // At rest tiles are cut at the exact display scale, so one texel is one
    // physical pixel and nothing is resampled. Only while the scale is
    // actually moving do they fall back to the ladder grid, where a tempo
    // sweep repositions textures instead of discarding them.
    // One texture column covers several physical pixels (about one logical
    // pixel), so the waveform is built from sturdy bars that move cleanly.
    const int columnPixels = waveform_render::waveformColumnPhysicalPixels(
        dpr, pixelsPerLine * dpr);
    const double columnScale = pixelsPerLine * dpr / columnPixels;
    const double rasterScale = waveform_render::selectRasterScale(
        scene->rasterScaleTracker, columnScale);
    m_lastRasterScale.store(rasterScale, std::memory_order_relaxed);
    m_lastRasterDisplayScale.store(columnScale, std::memory_order_relaxed);

    m_lastPlayheadSec.store(playheadSec, std::memory_order_relaxed);
    m_lastPixelsPerSecond.store(
        pixelsPerSecond,
        std::memory_order_relaxed);
    m_lastRenderedWidth.store(bounds.width(), std::memory_order_relaxed);

    const double velocity = playbackRate * snapshot->linesPerSecond * rasterScale;
    const int direction = (velocity > 0) - (velocity < 0);
    const bool outsideGuard = !scene->hasWindow || direction != scene->direction
        || playheadLine < scene->innerStartLine
        || playheadLine > scene->innerEndLine;
    const bool staticConfigurationChanged = !scene->hasWindow
        || !qFuzzyCompare(scene->playheadPosition, playheadPosition())
        || scene->trackGeneration != snapshot->trackGeneration
        || !qFuzzyCompare(scene->pixelsPerLine, pixelsPerLine)
        || !qFuzzyCompare(scene->devicePixelRatio, dpr)
        || scene->renderedSize != bounds.size();
    // The raster ladder can settle at the same display scale. Only the
    // waveform textures need replacing in that case.
    const bool rasterScaleChanged = !qFuzzyCompare(scene->rasterScale, rasterScale);
    if (scene->hasWindow && rasterScaleChanged)
        scene->beginZoomTransition();
    // Read once: m_stemOverlay is only replaced on the GUI thread, which is
    // blocked while the scene graph syncs.
    const auto stemOverlay = m_stemOverlay;
    const bool acceleratedStems = window()
        && window()->rendererInterface()->graphicsApi() != QSGRendererInterface::Software;
    const auto rasterStems = !acceleratedStems && stemOverlay && stemOverlay->changesMix()
        ? stemOverlay : nullptr;
    const std::uint64_t stemRevision = rasterStems ? rasterStems->revision : 0;
    const bool configurationChanged = staticConfigurationChanged
        || rasterScaleChanged
        || scene->dataGeneration != snapshot->dataGeneration
        || scene->stemRevision != stemRevision;
    const bool tilesReady = m_tilesReady.exchange(false, std::memory_order_acq_rel);
    const bool overlayConfigurationChanged = m_forceRebuild
        || staticConfigurationChanged;
    const bool windowConfigurationChanged = outsideGuard
        || staticConfigurationChanged || rasterScaleChanged;
    bool renderOriginChanged = false;

    const bool rebuild = m_forceRebuild || outsideGuard || configurationChanged || tilesReady;
    if (rebuild) {
        QElapsedTimer timer;
        timer.start();

        if (windowConfigurationChanged) {
            const double visibleLineCount = bounds.width() / std::max(pixelsPerLine, 1.0e-6);
            const auto guard = waveform_render::playbackGuard(visibleLineCount * rasterScale, velocity);
            scene->direction = direction;
            const double start = playheadLine - visibleLineCount * playheadPosition();
            scene->windowStartLine = static_cast<std::int64_t>(
                std::floor(start - guard.left / rasterScale));
            scene->windowEndLine = static_cast<std::int64_t>(
                std::ceil(start + visibleLineCount + guard.right / rasterScale));
            scene->playheadPosition = playheadPosition();
            // Keep local scene-graph coordinates small enough for float matrix
            // precision. Choosing an origin on the global physical-pixel grid
            // makes the rebase mathematically invisible to every timeline layer.
            constexpr double maximumPhysicalTranslation = 262'144.0;
            const bool renderOriginNeedsRebase = !scene->hasWindow
                || staticConfigurationChanged
                || std::abs((playheadLine - scene->renderOriginLine)
                            * pixelsPerLine * dpr) > maximumPhysicalTranslation;
            if (renderOriginNeedsRebase) {
                scene->renderOriginLine = waveform_render::pixelAlignedTimelineOrigin(
                    static_cast<double>(scene->windowStartLine), pixelsPerLine, dpr);
                renderOriginChanged = true;
            }
            scene->innerStartLine = playheadLine - std::min(guard.travel, guard.left * 0.58) / rasterScale;
            scene->innerEndLine = playheadLine + std::min(guard.travel, guard.right * 0.58) / rasterScale;
        }

        scene->positionZoomTransition(
            scene->renderOriginLine, pixelsPerLine, dpr,
            static_cast<float>(bounds.height()), snapshot->totalLineCount);

        const std::uint32_t sourceBegin = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
            scene->windowStartLine, 0, snapshot->totalLineCount));
        const std::uint32_t sourceEnd = static_cast<std::uint32_t>(std::clamp<std::int64_t>(
            scene->windowEndLine, 0, snapshot->totalLineCount));
        std::uint64_t renderedLineCount = 0;
        std::uint64_t visibleTileCount = 0;
        std::array<bool, kWaveformNodePoolSize> usedPoolSlots {};
        std::size_t assignedTileCount = 0;
        std::uint64_t textureUploadBytesThisFrame = 0;
        bool textureUploadDeferred = false;
        const int imageHeight = std::max(1, static_cast<int>(std::ceil(bounds.height() * dpr)));
        const auto playbackBudget = waveform_render::playbackUploadBytes(velocity, refreshHz,
            4ull * waveform_render::kRenderTileTexturePhysicalWidth * imageHeight);
        // Preserve the configured cap. Tall Retina tiles need more than the
        // normal 8 MiB burst budget at several tiles per refresh.
        static const auto fastLimit = textureUploadBudgetFromEnv(
            "BROCKDJ_WAVEFORM_UPLOAD_BUDGET_MAX_MB", 16ull * 1024 * 1024,
            initialTextureUploadBudgetBytesPerFrame(), 32ull * 1024 * 1024);
        const auto uploadBudgetBytes = std::max(m_textureUploadBudgetBytesPerFrame,
            std::min(fastLimit, playbackBudget));
        const bool visualBackgroundWorkEnabled
            = m_tileRasterizer->workEnabled();
        const auto canUploadTexture = [&](std::uint64_t bytes) {
            if (!visualBackgroundWorkEnabled)
                return false;
            // Always permit the first texture so an unusually large fallback
            // image cannot remain permanently deferred on a high-DPI display.
            return textureUploadBytesThisFrame == 0
                || bytes <= uploadBudgetBytes
                    - std::min(textureUploadBytesThisFrame,
                               uploadBudgetBytes);
        };

        const auto overviewSnapshot = trackData->getOverviewRgbSnapshot();
        const auto renderStyle = waveform_visual::normalizeStyle(
            m_renderStyle.load(std::memory_order_acquire));
        const auto detailPeaks = renderStyle != waveform_visual::WaveformRenderStyle::ThreeBand
                && trackData
            ? trackData->getPeakMipSnapshot() : nullptr;

        constexpr std::uint32_t fallbackWidth = 2048;
        // The whole-track fallback only ever carries fallbackWidth aggregated
        // samples. At normal deck zoom levels stretching it across the full
        // timeline magnifies each sample into a broad smear that looks like
        // real (but entirely fabricated) waveform detail. Suppress it past the
        // honesty budget and let the neutral background stand in until genuine
        // detail tiles arrive.
        const double fallbackMagnification =
            waveform_render::fallbackOverviewMagnification(
                fallbackWidth, snapshot->totalLineCount, pixelsPerLine, dpr);
        const bool fallbackMayRepresentDetail =
            waveform_render::fallbackOverviewMayRepresentDetail(
                fallbackMagnification);
        m_fallbackSuppressedFrameCount.fetch_add(
            fallbackMayRepresentDetail ? 0 : 1, std::memory_order_relaxed);
        if (fallbackMayRepresentDetail && overviewSnapshot
            && !overviewSnapshot->isEmpty()) {
            const auto fallbackHeight = static_cast<std::uint32_t>(std::max(
                1, static_cast<int>(std::ceil(bounds.height() * dpr))));
            const waveform_render::OverviewRenderKey fallbackKey{
                snapshot->trackGeneration,
                static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(
                    overviewSnapshot.get())),
                fallbackWidth,
                fallbackHeight,
                0,
                snapshot->totalLineCount,
                snapshot->totalLineCount,
                static_cast<std::uint8_t>(renderStyle),
                waveform_visual::revision(renderStyle)
            };
            const auto requestOverview = [&] {
                if (!visualBackgroundWorkEnabled)
                    return;
                if (scene->fallbackSource != overviewSnapshot) {
                    auto samples = std::make_shared<std::vector<
                        waveform_render::OverviewSample>>();
                    samples->reserve(static_cast<std::size_t>(
                        overviewSnapshot->size()));
                    for (const auto& frame : *overviewSnapshot) {
                        samples->push_back(
                            {frame.rms, frame.bass, frame.mid, frame.treble, frame.peak});
                    }
                    scene->fallbackSource = overviewSnapshot;
                    scene->fallbackSamples = std::move(samples);
                }
                m_tileRasterizer->requestOverview({fallbackKey, scene->fallbackSamples});
            };
            if (scene->fallbackNode && scene->fallbackKey
                && scene->fallbackKey->trackGeneration == fallbackKey.trackGeneration
                && scene->fallbackKey->renderStyle == fallbackKey.renderStyle
                && scene->fallbackKey->sourceEnd == fallbackKey.sourceEnd) {
                if (renderOriginChanged || !scene->fallbackVisible) {
                    positionFallbackOverview(
                        scene->fallbackNode, 0, snapshot->totalLineCount,
                        scene->renderOriginLine, pixelsPerLine, dpr,
                        static_cast<float>(bounds.height()));
                    scene->fallbackVisible = true;
                }
            } else if (scene->fallbackVisible) {
                clearWaveformTexture(scene->fallbackNode);
                scene->fallbackVisible = false;
            }
            if (!scene->fallbackKey || *scene->fallbackKey != fallbackKey) {
                if (const auto ready = m_tileRasterizer->findOverview(fallbackKey)) {
                    const auto bytes = static_cast<std::uint64_t>(
                        ready->image.sizeInBytes());
                    if (canUploadTexture(bytes)) {
                        const auto upload = uploadFallbackOverview(
                            scene->fallbackNode, *ready,
                            scene->renderOriginLine, pixelsPerLine,
                            dpr,
                            static_cast<float>(bounds.height()), window(),
                            scene->timeline, scene->zoomTransitionTimeline);
                        if (upload) {
                            scene->fallbackKey = fallbackKey;
                            scene->fallbackVisible = true;
                            scene->fallbackTextureBytes = upload->bytes;
                            textureUploadBytesThisFrame += upload->bytes;
                            m_textureUploadCount.fetch_add(1, std::memory_order_relaxed);
                            m_textureUploadBytes.fetch_add(upload->bytes,
                                                           std::memory_order_relaxed);
                            if (upload->replaced) {
                                m_textureReplacementCount.fetch_add(
                                    1, std::memory_order_relaxed);
                            }
                        }
                    } else {
                        textureUploadDeferred = true;
                    }
                } else {
                    requestOverview();
                }
            }

        } else if (scene->fallbackVisible) {
            clearWaveformTexture(scene->fallbackNode);
            scene->fallbackVisible = false;
        }
        QVarLengthArray<PreparedTileSlot, kWaveformNodePoolSize> preparedTiles;
        const auto selectedLodLevel
            = WaveformZoomController::lodLevelForPhysicalPixels(rasterScale);
        const double viewportBegin = (playheadLine
            - waveform_render::viewportPhysicalPixelCenter(bounds.width(), dpr, playheadPosition())
                / pixelsPerLine) * rasterScale;
        const double viewportEnd = viewportBegin + bounds.width() / pixelsPerLine * rasterScale;
        const auto handle = engine->waveformAudioHandle();
        const auto rate = handle.sampleRate();
        const double spp = rate / (snapshot->linesPerSecond * rasterScale);
        m_samplesPerPixel.store(rate / (pixelsPerSecond * dpr), std::memory_order_relaxed);
        const bool usePcm = handle.isValid() && spp > 0 && spp < 32;
        bool pendingPcm = false;
        int pcmCount = 0;
        if (sourceBegin < sourceEnd) {
            const auto physicalBegin = static_cast<std::int64_t>(std::floor(
                static_cast<double>(sourceBegin) * rasterScale));
            const auto physicalEnd = static_cast<std::int64_t>(std::ceil(
                static_cast<double>(sourceEnd) * rasterScale));
            const auto firstTile = waveform_render::firstRenderTile(physicalBegin);
            const auto lastTile = waveform_render::lastRenderTile(physicalEnd);
            if (windowConfigurationChanged)
                m_tileRasterizer->retainWindow(firstTile, lastTile, viewportBegin, viewportEnd, direction);
            for (auto tileIndex = firstTile;
                 tileIndex <= lastTile
                     && assignedTileCount < scene->waveformNodes.size();
                 ++tileIndex) {
                const std::size_t poolIndex = waveform_render::renderTilePoolSlot(
                    tileIndex, scene->waveformNodes.size());
                // The guarded window is deliberately narrower than the pool.
                // Stop safely if a future sizing change violates that invariant
                // instead of replacing a still-visible tile in the same frame.
                if (usedPoolSlots[poolIndex])
                    break;
                usedPoolSlots[poolIndex] = true;
                ++assignedTileCount;
                const auto tileSpan = waveform_render::renderTileSpan(
                    tileIndex, rasterScale, snapshot->totalLineCount);
                if (!tileSpan.hasSource()) {
                    clearWaveformTexture(scene->waveformNodes[poolIndex]);
                    scene->waveformTileKeys[poolIndex].reset();
                    scene->waveformRenderedLineCounts[poolIndex] = 0;
                    scene->waveformTextureBytes[poolIndex] = 0;
                    continue;
                }
                auto key = waveform_render::WaveformTileRasterizer::makeKey(
                    *snapshot, tileIndex, tileSpan, rasterScale,
                    imageHeight, dpr, selectedLodLevel,
                    acceleratedStems ? 0u : static_cast<std::uint32_t>(m_backgroundColor.rgba()),
                    renderStyle, stemRevision);
                if (detailPeaks && !detailPeaks->isEmpty()) {
                    // Invalidate the coarse tile as soon as the immutable
                    // high-resolution peaks are published.
                    key.sourceRevision ^= static_cast<std::uint64_t>(
                        reinterpret_cast<std::uintptr_t>(detailPeaks.get()));
                }
                if (renderStyle == waveform_visual::WaveformRenderStyle::EqColor)
                    key.eq = {float(engine->eqLow()), float(engine->eqMid()), float(engine->eqHigh())};
                if (usePcm)
                    key.pcmId = handle.id();
                const auto requiredViewKey = waveform_render::viewKeyFor(key);
                if (!scene->viewKey || *scene->viewKey != requiredViewKey) {
                    m_tileRasterizer->cancelPendingTiles();
                    const bool zoomTransition = scene->viewKey
                        && scene->viewKey->trackGeneration
                            == requiredViewKey.trackGeneration;
                    scene->viewKey = requiredViewKey;
                    ++scene->viewGeneration;
                    m_viewGeneration.store(scene->viewGeneration,
                                           std::memory_order_relaxed);
                    if (zoomTransition)
                        m_zoomTransitionCount.fetch_add(
                            1, std::memory_order_relaxed);
                }
                PreparedTileSlot prepared{poolIndex, tileSpan, key};
                prepared.priority = waveform_render::tileViewportPriority(
                    tileSpan.physicalBegin, tileSpan.physicalEnd, viewportBegin, viewportEnd, direction);
                prepared.alreadyDisplayed = waveform_render::currentRenderTileKey(
                    scene->waveformTileKeys[poolIndex], key);
                if (!prepared.alreadyDisplayed)
                    prepared.ready = m_tileRasterizer->find(key);
                if (usePcm && !prepared.ready && !prepared.alreadyDisplayed)
                    prepared.queued = m_tileRasterizer->isRequested(key);
                if (usePcm && !prepared.ready && !prepared.alreadyDisplayed && !prepared.queued) {
                    prepared.pcm = pinWaveformWindow(engine->waveformAudioCache(), handle,
                        tileSpan, spp, key.eq, renderStyle == waveform_visual::WaveformRenderStyle::ThreeBand,
                        pendingPcm);
                    if (!prepared.pcm) {
                        prepared.key.pcmId = 0;
                        prepared.alreadyDisplayed = waveform_render::currentRenderTileKey(
                            scene->waveformTileKeys[poolIndex], prepared.key);
                        if (!prepared.alreadyDisplayed)
                            prepared.ready = m_tileRasterizer->find(prepared.key);
                    }
                }
                pcmCount += prepared.key.pcmId != 0;
                preparedTiles.push_back(std::move(prepared));
            }
            // Request and upload on-screen tiles before guard-band tiles.
            std::sort(preparedTiles.begin(), preparedTiles.end(),
                      [](const auto& a, const auto& b) { return a.priority.rank < b.priority.rank; });
            for (const auto& prepared : preparedTiles) {
                if (!prepared.alreadyDisplayed && !prepared.ready && !prepared.queued) {
                    m_tileRasterizer->request({
                        prepared.key,
                        prepared.span,
                        snapshot,
                        rasterScale,
                        bounds.height(),
                        dpr,
                        prepared.priority.rank,
                        rasterStems,
                        detailPeaks, prepared.pcm, rate
                    });
                }
            }
        }

        m_pcmTiles.store(pcmCount, std::memory_order_relaxed);
        if (pendingPcm && !m_pcmRetryQueued.exchange(true)) {
            QTimer::singleShot(40, this, [this] {
                m_pcmRetryQueued.store(false);
                scheduleTileUpdate();
            });
        }
        std::uint64_t readyVisibleTiles = 0;
        std::uint64_t missingVisibleTiles = 0;
        bool viewportReady = true;
        bool hasViewportTiles = false;

        // Publish current tiles as soon as possible, keeping compatible
        // detail visible until its replacement can be uploaded.
        for (const auto& prepared : preparedTiles) {
            const auto poolIndex = prepared.poolIndex;
            const auto readyBefore = readyVisibleTiles;
            const bool replacementReady = prepared.ready
                && waveform_render::detailTileMayBeDisplayed(
                    prepared.ready->key == prepared.key, prepared.ready->hasAnySourceData);
            if (prepared.alreadyDisplayed) {
                ++readyVisibleTiles;
                if (renderOriginChanged) {
                    positionWaveformTile(
                        scene->waveformNodes[poolIndex], prepared.span,
                        scene->renderOriginLine, pixelsPerLine, rasterScale,
                        dpr, static_cast<float>(bounds.height()));
                }
            } else {
                std::optional<TextureUpload> upload;
                const bool uploadReadyButDeferred = replacementReady
                    && !canUploadTexture(static_cast<std::uint64_t>(
                        prepared.ready->image.sizeInBytes()));
                if (replacementReady && !uploadReadyButDeferred) {
                    upload = uploadWaveformTile(
                        scene->waveformNodes[poolIndex], *prepared.ready,
                        scene->renderOriginLine, pixelsPerLine, rasterScale, dpr,
                        static_cast<float>(bounds.height()), window(),
                        scene->timeline, scene->loopFill);
                }
                textureUploadDeferred |= uploadReadyButDeferred;
                if (upload) {
                    scene->waveformNodes[poolIndex]->configure(
                        prepared.span, rasterScale, snapshot->linesPerSecond);
                    scene->waveformRenderedLineCounts[poolIndex]
                        = upload->renderedColumns;
                    scene->waveformTextureBytes[poolIndex] = upload->bytes;
                    scene->waveformTileKeys[poolIndex] = prepared.key;
                    ++readyVisibleTiles;
                    textureUploadBytesThisFrame += upload->bytes;
                    m_textureUploadCount.fetch_add(1, std::memory_order_relaxed);
                    m_textureUploadBytes.fetch_add(upload->bytes,
                                                   std::memory_order_relaxed);
                    if (upload->replaced) {
                        m_textureReplacementCount.fetch_add(
                            1, std::memory_order_relaxed);
                    }
                } else if (scene->waveformTileKeys[poolIndex]
                           && waveform_render::canKeepDisplayedRenderTile(
                               *scene->waveformTileKeys[poolIndex], prepared.key)) {
                    ++missingVisibleTiles;
                    if (renderOriginChanged) {
                        positionWaveformTile(
                            scene->waveformNodes[poolIndex], prepared.span,
                            scene->renderOriginLine, pixelsPerLine, rasterScale,
                            dpr, static_cast<float>(bounds.height()));
                    }
                } else {
                    if (!uploadReadyButDeferred && scene->waveformTileKeys[poolIndex])
                        m_staleZoomTilesRejected.fetch_add(1, std::memory_order_relaxed);
                    if (prepared.ready && prepared.ready->hasAnySourceData
                        && !prepared.ready->hasCompleteSourceData) {
                        m_incompleteTileRejectedCount.fetch_add(1, std::memory_order_relaxed);
                    }
                    clearWaveformTexture(scene->waveformNodes[poolIndex]);
                    scene->waveformTileKeys[poolIndex].reset();
                    scene->waveformRenderedLineCounts[poolIndex] = 0;
                    scene->waveformTextureBytes[poolIndex] = 0;
                    ++missingVisibleTiles;
                }
            }
            renderedLineCount += scene->waveformRenderedLineCounts[poolIndex];
            ++visibleTileCount;
            if (prepared.priority.visible) {
                hasViewportTiles = true;
                viewportReady &= readyVisibleTiles != readyBefore;
            }
        }
        m_readyVisibleTileCount.store(readyVisibleTiles,
                                      std::memory_order_relaxed);
        m_missingVisibleTileCount.store(missingVisibleTiles,
                                        std::memory_order_relaxed);
        m_detailCoveragePermille.store(
            visibleTileCount == 0 ? 0
                : (readyVisibleTiles * 1000) / visibleTileCount,
            std::memory_order_relaxed);
        if (scene->zoomTransitionActive && hasViewportTiles && viewportReady) {
            scene->clearZoomTransition();
        }
        logDesktopWaveformComparison(
            *snapshot, selectedLodLevel, sourceBegin, sourceEnd,
            static_cast<std::uint32_t>(std::max(
                0, static_cast<int>(std::ceil(bounds.width() * dpr)))),
            renderedLineCount, missingVisibleTiles, scene->fallbackVisible,
            playheadLine);
        if (missingVisibleTiles > 0 && scene->fallbackVisible)
            m_overviewFallbackFrameCount.fetch_add(
                1, std::memory_order_relaxed);
        for (std::size_t poolIndex = 0;
            poolIndex < scene->waveformNodes.size(); ++poolIndex) {
            if (usedPoolSlots[poolIndex])
                continue;
            clearWaveformTexture(scene->waveformNodes[poolIndex]);
            scene->waveformTileKeys[poolIndex].reset();
            scene->waveformRenderedLineCounts[poolIndex] = 0;
            scene->waveformTextureBytes[poolIndex] = 0;
        }
        const auto gpuTextureBytes = std::accumulate(
            scene->waveformTextureBytes.cbegin(),
            scene->waveformTextureBytes.cend(),
            scene->fallbackTextureBytes
                + std::accumulate(scene->zoomTransitionTextureBytes.cbegin(),
                                  scene->zoomTransitionTextureBytes.cend(),
                                  std::uint64_t{0}));
        m_estimatedGpuTextureBytes.store(gpuTextureBytes,
                                         std::memory_order_relaxed);
        if (textureUploadDeferred && visualBackgroundWorkEnabled) {
            m_deferredTextureUploadCount.fetch_add(1, std::memory_order_relaxed);
            scheduleTileUpdate();
        }
        const auto maximumUploadBudget = maximumTextureUploadBudgetBytesPerFrame();
        if (textureUploadDeferred) {
            m_underusedTextureBudgetFrames = 0;
            if (m_textureUploadBudgetBytesPerFrame < maximumUploadBudget
                && textureUploadBytesThisFrame * 4 >= uploadBudgetBytes * 3) {
                m_textureUploadBudgetBytesPerFrame = std::min(
                    maximumUploadBudget,
                    m_textureUploadBudgetBytesPerFrame
                        + kTextureUploadBudgetStepBytesPerFrame);
                m_textureUploadBudgetIncreases.fetch_add(
                    1, std::memory_order_relaxed);
            }
        } else if (m_textureUploadBudgetBytesPerFrame
                       > initialTextureUploadBudgetBytesPerFrame()) {
            if (textureUploadBytesThisFrame * 4 < uploadBudgetBytes) {
                ++m_underusedTextureBudgetFrames;
            } else {
                m_underusedTextureBudgetFrames = 0;
            }
            if (m_underusedTextureBudgetFrames >= 45) {
                m_underusedTextureBudgetFrames = 0;
                m_textureUploadBudgetBytesPerFrame = std::max(
                    initialTextureUploadBudgetBytesPerFrame(),
                    m_textureUploadBudgetBytesPerFrame
                        - kTextureUploadBudgetStepBytesPerFrame);
            }
        }
        m_textureUploadBudgetBytes.store(uploadBudgetBytes, std::memory_order_relaxed);

        // Every timeline layer uses the same persistent origin. Replacing an
        // off-screen waveform chunk therefore cannot change the pixel phase of
        // either the audio columns or an overlay at a guarded window boundary.
        if (m_forceRebuild || windowConfigurationChanged || renderOriginChanged) {
            // Keep QSG float coordinates local. Building the beat geometry for
            // an entire hour-long track loses pixel precision at high zoom and
            // manifests as missing or warped grid lines on Vulkan.
            const double gridStartSec = static_cast<double>(scene->windowStartLine)
                / snapshot->linesPerSecond;
            const double gridEndSec = static_cast<double>(scene->windowEndLine)
                / snapshot->linesPerSecond;
            const auto beats = visibleBeatGrid(*trackData, gridStartSec, gridEndSec, true);
            const bool showRegularBeats =
                waveform_render::showRegularBeatGridTicks(pixelsPerSecond, trackData->getBpm());
            const double labelGap = downbeatLabelGap(bounds.width());
            waveform_render::DownbeatSpacing downbeatSpacing;
            waveform_render::DownbeatSpacing labelSpacing;
            std::vector<MarkerLine> regularBeats;
            std::vector<MarkerLine> downbeats;
            if (showRegularBeats)
                regularBeats.reserve(beats.size() * 3);
            downbeats.reserve((beats.size() / 4 + 1) * 3);
            std::array<bool, kDownbeatLabelNodePoolSize> usedLabelSlots{};
            // Labels use fixed-size fonts in logical pixels. A DPR change
            // still requires repainting their textures at the new resolution.
            if (!qFuzzyCompare(scene->devicePixelRatio, dpr)) {
                scene->downbeatLabelTexts.fill(QString());
                scene->cueLabelTexts.fill(QString());
            }
            const float height = static_cast<float>(bounds.height());
            const auto verticalLayout = waveform_render::verticalMarkerLayout(height);
            const float edgeInset = static_cast<float>(1.0 / dpr);
            // The audible pane retains full-height waveform geometry in Slip,
            // but its parent clips the lower half. Anchor markers to the visible edge.
            const float gridHeight = m_clipUpperHalf ? height * 0.5f : height;
            const auto appendTicks = [&](auto& markers, double seconds, QColor color,
                                         float length, float width) {
                const double line = seconds * snapshot->linesPerSecond;
                const float topEnd = std::min(edgeInset + length, gridHeight * 0.5f);
                const float bottomStart = gridHeight - topEnd;
                const float inset = std::min(edgeInset, topEnd);
                markers.push_back({line, color, inset, topEnd, width});
                if (bottomStart > topEnd)
                    markers.push_back({line, QColor(255, 255, 255, color.alpha() * 2 / 5),
                                       topEnd, bottomStart,
                                       waveform_render::markerPhysicalWidth(1.0, dpr)});
                markers.push_back({line, color, bottomStart, gridHeight - inset, width});
            };
            const qreal labelBottom = waveform_render::physicalPixelSnap(
                gridHeight - edgeInset, dpr);
            for (std::size_t index = 0; index < beats.size(); ++index) {
                const auto& beat = beats[index];
                if (index + 1 < beats.size() && beat.isBeat && beats[index + 1].isBeat) {
                    const auto& next = beats[index + 1];
                    const bool consecutive = next.beatInBar == beat.beatInBar % 4 + 1
                        && next.barNumber == beat.barNumber + (beat.beatInBar == 4 ? 1 : 0);
                    const int subdivisions = consecutive
                        ? waveform_render::beatGridSubdivisions(
                            (next.positionSec - beat.positionSec) * pixelsPerSecond)
                        : 1;
                    for (int part = 1; part < subdivisions; ++part) {
                        const double position = waveform_render::beatGridSubdivisionPosition(
                            beat.positionSec, next.positionSec, part, subdivisions);
                        if (position >= gridStartSec && position <= gridEndSec) {
                            const bool halfBeat = part * 2 == subdivisions;
                            const bool quarterBeat = !halfBeat && (part * 4) % subdivisions == 0;
                            appendTicks(regularBeats, position,
                                QColor(200, 210, 223, halfBeat ? 135 : quarterBeat ? 90 : 65),
                                verticalLayout.regularTickLength
                                    * (halfBeat ? 0.7f : quarterBeat ? 0.45f : 0.30f),
                                waveform_render::markerPhysicalWidth(halfBeat ? 1.5 : 1.0, dpr));
                        }
                    }
                }
                if (beat.positionSec < gridStartSec || beat.positionSec > gridEndSec)
                    continue;
                const bool isDownbeat = beat.isDownbeat || beat.beatInBar == 1;
                const double x = (beat.positionSec - gridStartSec) * pixelsPerSecond;
                if (isDownbeat
                        ? !downbeatSpacing.accept(x, kDownbeatTickGap)
                        : !showRegularBeats)
                    continue;
                const float tickLength = isDownbeat
                    ? verticalLayout.downbeatTickLength
                    : verticalLayout.regularTickLength;
                const QColor color = isDownbeat
                    ? QColor(242, 62, 72, 245)
                    : QColor(235, 240, 245, 132);
                const float markerWidth = waveform_render::markerPhysicalWidth(isDownbeat ? 2.5 : 1.5, dpr);
                auto& markers = isDownbeat ? downbeats : regularBeats;
                const double linePosition = beat.positionSec * snapshot->linesPerSecond;
                appendTicks(markers, beat.positionSec, color, tickLength, markerWidth);
                if (!isDownbeat
                    || !labelSpacing.accept(x, labelGap))
                    continue;
                // Bar identifiers may repeat in a sparse or imported grid.
                // Keep the preferred cache slot when possible, but never drop
                // a fitting label just because its slot is already in use.
                auto slot = static_cast<std::size_t>(beat.barNumber) % usedLabelSlots.size();
                const auto firstSlot = slot;
                while (usedLabelSlots[slot]) {
                    slot = (slot + 1) % usedLabelSlots.size();
                    if (slot == firstSlot)
                        break;
                }
                if (usedLabelSlots[slot])
                    continue;
                usedLabelSlots[slot] = true;
                updateTimelineBadge(
                    scene->downbeatLabels[slot], {linePosition, Qt::white, QString::number(brockdj::phrase::displayBar(beat.barNumber))},
                    window(), scene->timeline, scene->loopEdges, scene->renderOriginLine,
                    pixelsPerLine, dpr, labelBottom, scene->downbeatLabelTexts[slot],
                    scene->downbeatLabelColors[slot], scene->downbeatLabelRects[slot],
                    scene->downbeatLabelDprs[slot]);
            }
            for (std::size_t slot = 0; slot < usedLabelSlots.size(); ++slot) {
                if (!usedLabelSlots[slot]) {
                    clearWaveformTexture(scene->downbeatLabels[slot]);
                    scene->downbeatLabelRects[slot] = QRectF();
                }
            }
            writeMarkerGeometry(scene->regularBeats, regularBeats,
                                scene->renderOriginLine, pixelsPerLine, dpr);
            writeMarkerGeometry(scene->downbeats, downbeats,
                                scene->renderOriginLine, pixelsPerLine, dpr);

            std::vector<MarkerLine> cueLines;
            std::vector<CueLabel> cueLabels;
            const QVariantList cues = engine->hotCues();
            cueLines.reserve(static_cast<std::size_t>(cues.size() + 1));
            cueLabels.reserve(static_cast<std::size_t>(cues.size() + 1));
            for (const QVariant& cueValue : cues) {
                const QVariantMap cue = cueValue.toMap();
                if (!cue.value(QStringLiteral("set")).toBool())
                    continue;
                QColor color(cue.value(QStringLiteral("color")).toString());
                if (!color.isValid())
                    color = QColor(235, 65, 75);
                color.setAlpha(215);
                const double linePosition = cue.value(QStringLiteral("positionSec")).toDouble()
                    * snapshot->linesPerSecond;
                if (!std::isfinite(linePosition))
                    continue;
                cueLines.push_back({linePosition, color, 0.0f, height,
                    m_numberedCues ? float(1.5 * dpr) : verticalLayout.hotCueLinePhysicalWidth,
                    m_numberedCues ? waveform_render::mainCueCaps(height, 1.0f)
                                   : waveform_render::MainCueCaps{}});
                const int number = cue.value(QStringLiteral("index")).toInt() + 1;
                QString label = cue.value(QStringLiteral("label")).toString().trimmed();
                const QString fallback = QStringLiteral("HOT CUE %1").arg(number);
                if (m_numberedCues && label.compare(fallback, Qt::CaseInsensitive) == 0)
                    label.clear();
                else if (!m_numberedCues && label.isEmpty())
                    label = fallback;
                cueLabels.push_back({linePosition, color, label, m_numberedCues ? number : 0});
            }
            if (m_numberedCues) {
                // Keep the marker at its exact time. Shorten names before moving
                // adjacent badges, and never let the playhead cover the number.
                std::stable_sort(cueLabels.begin(), cueLabels.end(), [](const auto& a, const auto& b) {
                    return a.linePosition < b.linePosition;
                });
                double next = -std::numeric_limits<double>::infinity();
                for (std::size_t i = 0; i < cueLabels.size(); ++i) {
                    auto& badge = cueLabels[i];
                    const double x = badge.linePosition * pixelsPerLine;
                    if (!acceleratedStems)
                        badge.softwareHeight = height;
                    badge.offset = std::max(7.0, next - x);
                    next = x + badge.offset + 20;
                    if (i + 1 < cueLabels.size()) {
                        const double space = cueLabels[i + 1].linePosition * pixelsPerLine + 7 - next;
                        badge.nameWidth = int(std::clamp(space - 10, 0.0, 86.0));
                    }
                }
            }
            const double mainCueSec = engine->mainCueSec();
            if (std::isfinite(mainCueSec) && mainCueSec >= 0.0) {
                const double linePosition = mainCueSec * snapshot->linesPerSecond;
                const QColor color(255, 70, 78, 210);
                cueLines.push_back({linePosition, color, 0.0f, height,
                                    verticalLayout.cueLinePhysicalWidth,
                                    waveform_render::mainCueCaps(height, kCueBadgeHeight)});
                // A hot cue stored on the main cue point already carries a badge there; a second one on top
                // of it only produces an unreadable pile of letters.
                const bool coveredByHotCue = std::any_of(cueLabels.begin(), cueLabels.end(), [&](const CueLabel& other) {
                    return std::abs(other.linePosition - linePosition) * pixelsPerLine < 48.0;
                });
                if (!coveredByHotCue)
                    cueLabels.push_back({linePosition, color, QStringLiteral("CUE"), 0, m_numberedCues});
            }
            writeMarkerGeometry(scene->cueLines, cueLines,
                                scene->renderOriginLine, pixelsPerLine, dpr);
            std::size_t labelIndex = 0;
            for (; labelIndex < cueLabels.size()
                   && labelIndex < scene->cueLabels.size(); ++labelIndex) {
                scene->cueLabels[labelIndex] = replaceCueLabelNode(
                    scene->cueLabels[labelIndex], scene->timeline,
                    cueLabels[labelIndex], window(), scene->renderOriginLine,
                    pixelsPerLine, dpr, scene->cueLabelTexts[labelIndex],
                    scene->cueLabelColors[labelIndex],
                    scene->cueLabelRects[labelIndex]);
                m_sceneGraphNodeCreationCount.fetch_add(1, std::memory_order_relaxed);
            }
            for (; labelIndex < scene->cueLabels.size(); ++labelIndex) {
                scene->cueLabelTexts[labelIndex].clear();
                scene->cueLabelColors[labelIndex] = QColor();
                scene->cueLabelRects[labelIndex] = QRectF();
                if (!scene->cueLabels[labelIndex])
                    continue;
                scene->timeline->removeChildNode(scene->cueLabels[labelIndex]);
                delete scene->cueLabels[labelIndex];
                scene->cueLabels[labelIndex] = nullptr;
            }
        }

        scene->trackGeneration = snapshot->trackGeneration;
        scene->dataGeneration = snapshot->dataGeneration;
        scene->stemRevision = stemRevision;
        scene->pixelsPerLine = pixelsPerLine;
        scene->rasterScale = rasterScale;
        scene->devicePixelRatio = dpr;
        scene->renderedSize = bounds.size();
        scene->hasWindow = true;
        m_forceRebuild = false;

        m_geometryRebuildCount.fetch_add(1, std::memory_order_relaxed);
        m_lastRenderedLineCount.store(renderedLineCount, std::memory_order_relaxed);
        m_lastVisibleChunkCount.store(visibleTileCount, std::memory_order_relaxed);
        updateWorst(m_worstGeometryBuildUsec,
                    static_cast<std::uint64_t>(timer.nsecsElapsed() / 1000));
    }

    const bool loopComplete = engine->loopOutPosition() > engine->loopInPosition();
    const double visualLoopOut = loopComplete
        ? engine->loopOutPosition()
        : engine->loopPreviewOutPosition();
    const bool loopVisible = engine->loopInSet()
        && visualLoopOut > engine->loopInPosition();
    const int loopAppearance = engine->loopActive() && loopComplete
        ? 2
        : (loopComplete ? 0 : 1);
    const double loopInLine = engine->loopInPosition() * snapshot->linesPerSecond;
    const double loopOutLine = visualLoopOut * snapshot->linesPerSecond;
    const float loopTabHeight = std::min(16.0f, static_cast<float>(bounds.height() * 0.35));
    const QColor loopTabColor = loopAppearance == 2 ? QColor(77, 203, 255)
        : loopAppearance == 1 ? QColor(62, 123, 155) : QColor(56, 91, 113);
    const bool loopGeometryChanged = overlayConfigurationChanged
        || renderOriginChanged
        || scene->loopVisible != loopVisible
        || scene->loopAppearance != loopAppearance
        || !qFuzzyCompare(scene->loopInLine, loopInLine)
        || !qFuzzyCompare(scene->loopOutLine, loopOutLine);

    if (loopGeometryChanged) {
        auto* loopGeometry = scene->loopFill->geometry();
        auto* tabGeometry = scene->loopTab->geometry();
        std::array<MarkerLine, 2> loopEdges {};
        std::size_t loopEdgeCount = 0;
        if (loopVisible) {
            const int fillAlpha = loopAppearance == 2 ? 22 : (loopAppearance == 1 ? 14 : 9);
            const QColor edgeColor(255, 255, 255, loopAppearance == 2 ? 255 : 185);
            const float x0 = static_cast<float>(waveform_render::snappedTimelineX(
                loopInLine, scene->renderOriginLine, pixelsPerLine, dpr));
            const float x1 = static_cast<float>(waveform_render::snappedTimelineX(
                loopOutLine, scene->renderOriginLine, pixelsPerLine, dpr));
            loopGeometry->allocate(4);
            auto* vertices = loopGeometry->vertexDataAsColoredPoint2D();
            const float h = static_cast<float>(bounds.height());
            setPremultipliedVertex(vertices[0], x0, 0.0f, 70, 190, 255, fillAlpha);
            setPremultipliedVertex(vertices[1], x0, h, 70, 190, 255, fillAlpha);
            setPremultipliedVertex(vertices[2], x1, 0.0f, 70, 190, 255, fillAlpha);
            setPremultipliedVertex(vertices[3], x1, h, 70, 190, 255, fillAlpha);
            tabGeometry->allocate(4);
            auto* tab = tabGeometry->vertexDataAsColoredPoint2D();
            for (int i = 0; i < 4; ++i) {
                setPremultipliedVertex(tab[i], i < 2 ? x0 : x1, i % 2 == 0 ? 0.0f : loopTabHeight,
                                       loopTabColor.red(), loopTabColor.green(), loopTabColor.blue(), 255);
            }
            loopEdges[loopEdgeCount++] = {
                loopInLine, edgeColor, 0.0f, h, 3.0f};
            loopEdges[loopEdgeCount++] = {
                loopOutLine, edgeColor, 0.0f, h, 3.0f};
        } else {
            loopGeometry->allocate(0);
            tabGeometry->allocate(0);
        }
        scene->loopFill->markDirty(QSGNode::DirtyGeometry);
        scene->loopTab->markDirty(QSGNode::DirtyGeometry);
        writeMarkerGeometry(scene->loopEdges, loopEdges.data(), loopEdgeCount,
                            scene->renderOriginLine, pixelsPerLine, dpr);
        scene->loopVisible = loopVisible;
        scene->loopInLine = loopInLine;
        scene->loopOutLine = loopOutLine;
        scene->loopAppearance = loopAppearance;
    }

    // Snap the shared timeline to whole physical pixels. A fractional shift
    // makes linear texture filtering blend neighbouring columns, so the
    // waveform and grid ticks pulse between crisp/bright and soft/dim while
    // scrolling. On the pixel grid every frame has identical contrast.
    const double timelineTranslation = waveform_render::pixelSnappedTimelineTranslation(
        bounds.width(), playheadLine, scene->renderOriginLine, pixelsPerLine, dpr,
        playheadPosition());
    // Opt-in frame trace for diagnosing scrolling jitter on real hardware:
    // BROCKDJ_WAVEFORM_TRACE=/path/file.csv, one row per rendered frame.
    if (static const QByteArray tracePath = qgetenv("BROCKDJ_WAVEFORM_TRACE"); !tracePath.isEmpty()) {
        static QFile traceFile;
        static QTextStream trace;
        if (!traceFile.isOpen()) {
            traceFile.setFileName(QString::fromLocal8Bit(tracePath));
            if (traceFile.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
                trace.setDevice(&traceFile);
                trace << "t,item,refreshHz,rawSec,shownSec,rate,rasterScale,displayScale,transSmooth,transSnapped,"
                         "rebuild,outsideGuard,rasterChanged,tilesReady,tempo,dpr,width,updateMs\n";
            }
        }
        if (traceFile.isOpen()) {
            const double t = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            trace.setRealNumberPrecision(9);
            trace << t << ',' << quintptr(this) << ',' << refreshHz << ',' << rawPlayheadSec << ','
                  << playheadSec << ',' << playbackRate << ',' << rasterScale << ',' << pixelsPerLine * dpr << ','
                  << waveform_render::smoothTimelineTranslation(bounds.width(), playheadLine,
                         scene->renderOriginLine, pixelsPerLine, dpr, playheadPosition())
                  << ',' << timelineTranslation << ',' << int(rebuild) << ',' << int(outsideGuard) << ','
                  << int(rasterScaleChanged) << ',' << int(tilesReady) << ',' << tempoRatio() << ','
                  << dpr << ',' << bounds.width() << ','
                  << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - traceFrameStart).count() << '\n';
            trace.flush();
        }
    }
    if (loopVisible && loopTabHeight >= 14.0f) {
        const double left = std::max(-timelineTranslation,
            waveform_render::snappedTimelineX(loopInLine, scene->renderOriginLine, pixelsPerLine, dpr));
        const double right = std::min(bounds.width() - timelineTranslation,
            waveform_render::snappedTimelineX(loopOutLine, scene->renderOriginLine, pixelsPerLine, dpr));
        if (right - left >= 16.0) {
            const double beats = engine->loopLengthBeats();
            const QString label = loopComplete && std::isfinite(beats) && beats > 0.0
                ? tr("%1 beats").arg(QString::number(beats, 'g', 3))
                : loopComplete ? tr("%1 s").arg(visualLoopOut - engine->loopInPosition(), 0, 'f', 2)
                               : tr("LOOP");
            const auto labelColor = loopAppearance == 2 ? QColor(10, 29, 41) : QColor(246, 247, 250);
            updateTimelineBadge(scene->loopLabel, {loopInLine, labelColor, label}, window(),
                                scene->timeline, scene->cueLines, scene->renderOriginLine,
                                pixelsPerLine, dpr, 0.0, scene->loopLabelText,
                                scene->loopLabelColor, scene->loopLabelRect, scene->loopLabelDpr, true);
            if (scene->loopLabel && scene->loopLabelRect.width() <= right - left) {
                auto rect = scene->loopLabelRect;
                rect.moveCenter(QPointF((left + right) * 0.5, loopTabHeight * 0.5));
                scene->loopLabel->setRect(rect);
            } else {
                clearWaveformTexture(scene->loopLabel);
            }
        } else {
            clearWaveformTexture(scene->loopLabel);
        }
    } else {
        clearWaveformTexture(scene->loopLabel);
    }
    // A transform-only frame needs no material updates on the tile pools.
    if (acceleratedStems && (rebuild || scene->appliedOverlay != stemOverlay
                             || scene->appliedBackground != m_backgroundColor)) {
        for (auto* node : scene->waveformNodes)
            if (node)
                node->setStems(stemOverlay, m_backgroundColor);
        for (auto* node : scene->zoomTransitionNodes)
            if (node)
                node->setStems(stemOverlay, m_backgroundColor);
        scene->appliedOverlay = stemOverlay;
        scene->appliedBackground = m_backgroundColor;
    }
    QMatrix4x4 transform;
    transform.translate(static_cast<float>(timelineTranslation), 0.0f);
    scene->timeline->setMatrix(transform);
    scene->timeline->markDirty(QSGNode::DirtyMatrix);
    m_transformUpdateCount.fetch_add(1, std::memory_order_relaxed);
    // The tracker works in column units (one column may span several physical
    // pixels), so compare against the same unit it was fed.
    if (waveform_render::rasterScaleSettlePending(scene->rasterScaleTracker,
                                                  columnScale)) {
        scheduleTileUpdate();
    }
    const auto hasVisibleTile = [](const auto& nodes) {
        return std::any_of(nodes.cbegin(), nodes.cend(),
                           [](const auto* node) { return node && node->hasVisibleTexture(); });
    };
    const bool hasRenderableWaveform = scene->fallbackVisible || hasVisibleTile(scene->waveformNodes)
        || (scene->zoomTransitionActive && hasVisibleTile(scene->zoomTransitionNodes));
    if (hasRenderableWaveform)
        markContentReady();
    return scene;
}

QVariantList ScrollingWaveformItem::beatLabels() const
{
    QVariantList result;
    if (!m_engine || !m_engine->getTrackData())
        return result;

    const double width = m_lastRenderedWidth.load(std::memory_order_relaxed);
    const double pixelsPerSecond = m_lastPixelsPerSecond.load(std::memory_order_relaxed);
    const double playheadSec = m_lastPlayheadSec.load(std::memory_order_relaxed);
    if (width <= 0.0 || pixelsPerSecond <= 0.0)
        return result;

    const double position = playheadPosition();
    const auto beats = visibleBeatGrid(*m_engine->getTrackData(),
                                       playheadSec - width * position / pixelsPerSecond,
                                       playheadSec + width * (1.0 - position) / pixelsPerSecond);
    const double dpr = window()
        ? std::max(1.0, window()->effectiveDevicePixelRatio()) : 1.0;
    const double viewportCenter = waveform_render::viewportPhysicalPixelCenter(
        width, dpr, position);
    const bool showRegularBeats = waveform_render::showRegularBeatGridTicks(
        pixelsPerSecond, m_engine->getTrackData()->getBpm());
    const double labelGap = downbeatLabelGap(width);
    waveform_render::DownbeatSpacing downbeatSpacing;
    waveform_render::DownbeatSpacing labelSpacing;
    waveform_render::DownbeatSpacing regularSpacing;
    for (const auto& beat : beats) {
        const bool isDownbeat = beat.isDownbeat || beat.beatInBar == 1;
        const double x = viewportCenter
            + (beat.positionSec - playheadSec) * pixelsPerSecond;
        if (x < 0.0 || x > width)
            continue;
        if (isDownbeat
                ? !downbeatSpacing.accept(x, kDownbeatTickGap)
                    || !labelSpacing.accept(x, labelGap)
                : !showRegularBeats || !regularSpacing.accept(x, 20.0))
            continue;
        QVariantMap marker;
        marker.insert(QStringLiteral("x"), x);
        marker.insert(QStringLiteral("text"),
                      QString::number(isDownbeat ? brockdj::phrase::displayBar(beat.barNumber) : beat.beatInBar));
        marker.insert(QStringLiteral("isDownbeat"), isDownbeat);
        result.push_back(marker);
    }
    return result;
}

QVariantMap ScrollingWaveformItem::renderStats() const
{
    QVariantMap stats;
    const auto tileStats = m_tileRasterizer->stats();
    const double spp = m_samplesPerPixel.load();
    stats.insert(QStringLiteral("samplesPerPixel"), spp);
    stats.insert(QStringLiteral("pcmTiles"), m_pcmTiles.load());
    const auto api = window() ? window()->rendererInterface()->graphicsApi() : QSGRendererInterface::Unknown;
    const char* backend = "Other";
    switch (api) {
    case QSGRendererInterface::Metal: backend = "Metal"; break;
    case QSGRendererInterface::Vulkan: backend = "Vulkan"; break;
    case QSGRendererInterface::Direct3D11: backend = "D3D11"; break;
    case QSGRendererInterface::OpenGL: backend = "OpenGL"; break;
    case QSGRendererInterface::Software: backend = "Software"; break;
    default: break;
    }
    stats.insert(QStringLiteral("backend"), QString::fromLatin1(backend));
    stats.insert(QStringLiteral("densityMix"), waveform_render::densityMix(spp));
    stats.insert(QStringLiteral("frames"),
                 QVariant::fromValue<qulonglong>(m_frameCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("frameCount"),
                 QVariant::fromValue<qulonglong>(m_frameCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("geometryRebuilds"),
                 QVariant::fromValue<qulonglong>(m_geometryRebuildCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("geometryRebuildCount"),
                 QVariant::fromValue<qulonglong>(m_geometryRebuildCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("transformUpdates"),
                 QVariant::fromValue<qulonglong>(m_transformUpdateCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("transformUpdateCount"),
                 QVariant::fromValue<qulonglong>(m_transformUpdateCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("sceneGraphNodeCreations"),
                 QVariant::fromValue<qulonglong>(m_sceneGraphNodeCreationCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("renderedLines"),
                 QVariant::fromValue<qulonglong>(m_lastRenderedLineCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("visibleChunks"),
                 QVariant::fromValue<qulonglong>(m_lastVisibleChunkCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("visibleTiles"),
                 QVariant::fromValue<qulonglong>(m_lastVisibleChunkCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("readyVisibleTiles"),
                 QVariant::fromValue<qulonglong>(m_readyVisibleTileCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("missingVisibleTiles"),
                 QVariant::fromValue<qulonglong>(m_missingVisibleTileCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("detailCoveragePercent"),
                 static_cast<double>(m_detailCoveragePermille.load(std::memory_order_relaxed)) / 10.0);
    stats.insert(QStringLiteral("overviewFallbackFrames"),
                 QVariant::fromValue<qulonglong>(m_overviewFallbackFrameCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("fallbackSuppressedFrames"),
                 QVariant::fromValue<qulonglong>(m_fallbackSuppressedFrameCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("viewGeneration"),
                 QVariant::fromValue<qulonglong>(m_viewGeneration.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("trackGeneration"),
                 QVariant::fromValue<qulonglong>(m_trackGeneration.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("zoomTransitions"),
                 QVariant::fromValue<qulonglong>(m_zoomTransitionCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("staleZoomTilesRejected"),
                 QVariant::fromValue<qulonglong>(m_staleZoomTilesRejected.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("textureUploads"),
                 QVariant::fromValue<qulonglong>(m_textureUploadCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("textureReplacements"),
                 QVariant::fromValue<qulonglong>(m_textureReplacementCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("textureUploadBytes"),
                 QVariant::fromValue<qulonglong>(m_textureUploadBytes.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("tilePoolCapacity"),
                 static_cast<qulonglong>(kWaveformNodePoolSize));
    stats.insert(QStringLiteral("tilePhysicalWidth"),
                 static_cast<qlonglong>(waveform_render::kRenderTilePhysicalWidth));
    stats.insert(QStringLiteral("tileTexturePhysicalWidth"),
                 waveform_render::kRenderTileTexturePhysicalWidth);
    stats.insert(QStringLiteral("tileFilterGutterPhysicalPixels"),
                 waveform_render::kRenderTileFilterGutterPhysicalPixels);
    stats.insert(QStringLiteral("waveformColumnsPerPhysicalPixel"), 1.0);
    // At rest this must read 1.0: one texel on one physical pixel, nothing
    // resampled. A lasting value away from 1.0 means tiles are stuck on the
    // ladder cut and the view carries a standing thick/thin ripple.
    const double displayScale = m_lastRasterDisplayScale.load(
        std::memory_order_relaxed);
    const double appliedRasterScale = m_lastRasterScale.load(
        std::memory_order_relaxed);
    stats.insert(QStringLiteral("rasterScaleStretch"),
                 appliedRasterScale > 0.0 ? displayScale / appliedRasterScale
                                          : 0.0);
    stats.insert(QStringLiteral("rasterScalePixelExact"),
                 appliedRasterScale > 0.0
                     && waveform_render::rasterScaleMatchesDisplay(
                         appliedRasterScale, displayScale));
    stats.insert(QStringLiteral("rasterWorkEnabled"), tileStats.workEnabled);
    stats.insert(QStringLiteral("tileUpdateQueued"),
                 m_tileUpdateQueued.load(std::memory_order_relaxed));
    stats.insert(QStringLiteral("tileCacheHits"),
                 QVariant::fromValue<qulonglong>(tileStats.cacheHits));
    stats.insert(QStringLiteral("tileCacheMisses"),
                 QVariant::fromValue<qulonglong>(tileStats.cacheMisses));
    stats.insert(QStringLiteral("tileCacheBytes"),
                 QVariant::fromValue<qulonglong>(tileStats.cacheBytes));
    stats.insert(QStringLiteral("tileCacheBudgetBytes"),
                 QVariant::fromValue<qulonglong>(tileStats.cacheBudgetBytes));
    stats.insert(QStringLiteral("estimatedGpuTextureBytes"),
                 QVariant::fromValue<qulonglong>(
                     m_estimatedGpuTextureBytes.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("tileCacheEntries"),
                 QVariant::fromValue<qulonglong>(tileStats.cacheEntries));
    stats.insert(QStringLiteral("pendingTileRequests"),
                 QVariant::fromValue<qulonglong>(tileStats.pendingRequests));
    stats.insert(QStringLiteral("rasterizedTiles"),
                 QVariant::fromValue<qulonglong>(tileStats.rasterizedTiles));
    stats.insert(QStringLiteral("discardedStaleTiles"),
                 QVariant::fromValue<qulonglong>(tileStats.discardedTiles));
    stats.insert(QStringLiteral("incompleteTileRejectedCount"),
                 QVariant::fromValue<qulonglong>(
                     m_incompleteTileRejectedCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("worstTileRasterUsec"),
                 QVariant::fromValue<qulonglong>(tileStats.worstRasterUsec));
    stats.insert(QStringLiteral("worstRasterUsec"),
                 QVariant::fromValue<qulonglong>(tileStats.worstRasterUsec));
    stats.insert(QStringLiteral("worstGeometryBuildUsec"),
                 QVariant::fromValue<qulonglong>(m_worstGeometryBuildUsec.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("worstPaintNodeUsec"),
                 QVariant::fromValue<qulonglong>(m_worstPaintNodeUsec.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("worstSnapshotAcquireUsec"),
                 QVariant::fromValue<qulonglong>(m_worstSnapshotAcquireUsec.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("deferredResizeFrames"),
                 QVariant::fromValue<qulonglong>(
                     m_deferredResizeFrameCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("deferredTextureUploads"),
                 QVariant::fromValue<qulonglong>(
                     m_deferredTextureUploadCount.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("textureUploadBudgetBytesPerFrame"),
                 QVariant::fromValue<qulonglong>(
                     m_textureUploadBudgetBytes.load(std::memory_order_relaxed)));
    stats.insert(QStringLiteral("textureUploadBudgetEscalations"),
                 QVariant::fromValue<qulonglong>(
                     m_textureUploadBudgetIncreases.load(std::memory_order_relaxed)));
    return stats;
}

void ScrollingWaveformItem::resetRenderStats()
{
    m_tileRasterizer->resetStats();
    m_frameCount.store(0, std::memory_order_relaxed);
    m_geometryRebuildCount.store(0, std::memory_order_relaxed);
    m_transformUpdateCount.store(0, std::memory_order_relaxed);
    m_sceneGraphNodeCreationCount.store(0, std::memory_order_relaxed);
    m_lastRenderedLineCount.store(0, std::memory_order_relaxed);
    m_lastVisibleChunkCount.store(0, std::memory_order_relaxed);
    m_readyVisibleTileCount.store(0, std::memory_order_relaxed);
    m_missingVisibleTileCount.store(0, std::memory_order_relaxed);
    m_detailCoveragePermille.store(0, std::memory_order_relaxed);
    m_overviewFallbackFrameCount.store(0, std::memory_order_relaxed);
    m_fallbackSuppressedFrameCount.store(0, std::memory_order_relaxed);
    m_viewGeneration.store(0, std::memory_order_relaxed);
    m_trackGeneration.store(0, std::memory_order_relaxed);
    m_zoomTransitionCount.store(0, std::memory_order_relaxed);
    m_staleZoomTilesRejected.store(0, std::memory_order_relaxed);
    m_textureUploadCount.store(0, std::memory_order_relaxed);
    m_textureReplacementCount.store(0, std::memory_order_relaxed);
    m_textureUploadBytes.store(0, std::memory_order_relaxed);
    m_estimatedGpuTextureBytes.store(0, std::memory_order_relaxed);
    m_incompleteTileRejectedCount.store(0, std::memory_order_relaxed);
    m_worstGeometryBuildUsec.store(0, std::memory_order_relaxed);
    m_worstPaintNodeUsec.store(0, std::memory_order_relaxed);
    m_worstSnapshotAcquireUsec.store(0, std::memory_order_relaxed);
    m_deferredResizeFrameCount.store(0, std::memory_order_relaxed);
    m_deferredTextureUploadCount.store(0, std::memory_order_relaxed);
    m_textureUploadBudgetIncreases.store(0, std::memory_order_relaxed);
    m_underusedTextureBudgetFrames = 0;
    m_textureUploadBudgetBytesPerFrame = initialTextureUploadBudgetBytesPerFrame();
    m_textureUploadBudgetBytes.store(
        m_textureUploadBudgetBytesPerFrame, std::memory_order_relaxed);
}
