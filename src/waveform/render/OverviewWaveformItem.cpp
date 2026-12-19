#include "OverviewWaveformItem.h"
#include "CueBadge.h"

#include "stems/StemWaveformOverlay.h"
#include "StemWaveformAnimator.h"
#include "WaveformRenderMath.h"
#include "waveform/WaveformVisualStyle.h"

#include <QPainter>
#include <QQuickWindow>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {

QColor visualColor(const waveform_visual::Rgb8& color, float opacity = 1.0f)
{
    return QColor(color[0], color[1], color[2], std::clamp(
        static_cast<int>(std::lround(std::clamp(opacity, 0.0f, 1.0f) * 255.0f)),
        0, 255));
}

// Shared visual primitive for the compact and expanded overview.  Its
// component ranges come from WaveformVisualStyle, the same mapping used by
// scrolling tiles and their fallback overview texture.
void paintVisualColumn(QPainter* painter, int x, double top, double bottom,
                       const waveform_visual::WaveformVisual& visual,
                       double baseline, double scale, bool rectified,
                       float audibleGain, float opacityScale)
{
    waveform_visual::drawLayers(visual, top, bottom, baseline, scale, true,
        rectified, audibleGain, [&](const auto& layer, double begin, double end) {
            if (end > begin)
                painter->fillRect(QRectF(x, begin, 1.0, end - begin),
                                  visualColor(layer.color, layer.opacity * opacityScale));
        });
}

// A peak describes the loudest instant inside an overview column. The
// one-sided overview shows sustained energy so repeated transients do not
// fill entire sections to the same height.
float overviewAmplitude(bool rectified, bool rgb, float peak,
                        float rms, float foldedEnergy) noexcept
{
    if (!rgb)
        return waveform_visual::logarithmicAmplitude(foldedEnergy);
    // A small measured peak contribution preserves isolated attacks, while
    // RMS still determines how full sustained sections appear.
    return rectified ? std::sqrt(std::lerp(rms * rms, peak * peak, 0.12f)) : peak;
}

const QColor kMutedStemGrey(92, 95, 104, 150);


} // namespace

OverviewWaveformItem::OverviewWaveformItem(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
    connect(this, &OverviewWaveformItem::numberedCuesChanged, this, [this] { update(); });
    setAntialiasing(true);
    setOpaquePainting(false);
    setRenderTarget(QQuickPaintedItem::FramebufferObject);
    // The live-resize policy temporarily hides this item until its dimensions
    // settle. Prefer the cheap FBO resize path for the final transition rather
    // than preserving pixels that will be repainted immediately afterwards.
    setPerformanceHint(QQuickPaintedItem::FastFBOResizing, true);

    m_stemAnimator = new StemWaveformAnimator(this, [this] {
        m_stemOverlay = m_stemAnimator->frame();
        if (!m_stemOverlay) {
            m_stemEnergyData.reset();
            m_stemEnergy.clear();
        }
        update();
    });
    m_stemOverlayPoll = new QTimer(this);
    m_stemOverlayPoll->setInterval(250);
    connect(m_stemOverlayPoll, &QTimer::timeout, this, &OverviewWaveformItem::refreshStemOverlay);

    m_updateThrottle = new QTimer(this);
    m_updateThrottle->setSingleShot(true);
    m_updateThrottle->setInterval(m_updateIntervalMs);
    connect(m_updateThrottle, &QTimer::timeout, this, [this]() { update(); });
    m_resizeThrottle = new QTimer(this);
    m_resizeThrottle->setSingleShot(true);
    m_resizeThrottle->setInterval(120);
    connect(m_resizeThrottle, &QTimer::timeout, this, [this]() {
        if (!m_resizeDeferred)
            return;
        m_resizeDeferred = false;
        emit resizeDeferredChanged();
        update();
    });
}

void OverviewWaveformItem::setEngine(DjEngine* engine)
{
    if (m_engine == engine)
        return;

    if (m_engine)
        disconnect(m_engine, nullptr, this, nullptr);

    m_engine = engine;

    if (m_engine) {
        const auto refreshEq = [this] {
            if (waveform_visual::normalizeStyle(m_renderStyle) != waveform_visual::WaveformRenderStyle::EqColor)
                return;
            m_lineOverviewStyle = -1;
            if (!m_updateThrottle->isActive())
                m_updateThrottle->start();
        };
        connect(m_engine, &DjEngine::eqLowChanged, this, refreshEq);
        connect(m_engine, &DjEngine::eqMidChanged, this, refreshEq);
        connect(m_engine, &DjEngine::eqHighChanged, this, refreshEq);
        connect(m_engine, &DjEngine::trackLoaded,    this, &OverviewWaveformItem::onTrackLoaded,    Qt::UniqueConnection);
        connect(m_engine, &DjEngine::trackEjected,   this, &OverviewWaveformItem::onTrackEjected,   Qt::UniqueConnection);
        connect(m_engine, &DjEngine::hotCuesChanged,  this, &OverviewWaveformItem::onHotCuesChanged,  Qt::UniqueConnection);
        connect(m_engine, &DjEngine::mainCueChanged, this, &OverviewWaveformItem::onHotCuesChanged, Qt::UniqueConnection);
        connect(m_engine, &DjEngine::stemGainsChanged, this, &OverviewWaveformItem::refreshStemOverlay);
        connect(m_engine, &DjEngine::stemsStateChanged, this, &OverviewWaveformItem::refreshStemOverlay);
    }

    refreshStemOverlay();
    emit engineChanged();
    update();
}

void OverviewWaveformItem::setRectified(bool v)
{
    if (m_rectified == v)
        return;

    m_rectified = v;
    emit rectifiedChanged();
    update();
}

void OverviewWaveformItem::setRenderStyle(int style)
{
    const int normalized = static_cast<int>(waveform_visual::normalizeStyle(style));
    if (m_renderStyle == normalized)
        return;
    m_renderStyle = normalized;
    // This item owns only rendered pixels.  The neutral overview snapshot and
    // all analysis/cache data remain untouched.
    m_frameCache = {};
    emit renderStyleChanged();
    update();
}

void OverviewWaveformItem::setUpdateIntervalMs(int intervalMs)
{
    const int bounded = std::clamp(intervalMs, 16, 2000);
    if (m_updateIntervalMs == bounded)
        return;
    m_updateIntervalMs = bounded;
    m_updateThrottle->setInterval(m_updateIntervalMs);
    emit updateIntervalMsChanged();
}

void OverviewWaveformItem::geometryChange(const QRectF& newGeometry,
                                          const QRectF& oldGeometry)
{
    QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
    if (newGeometry.size() == oldGeometry.size())
        return;

    if (!m_resizeDeferred) {
        m_resizeDeferred = true;
        emit resizeDeferredChanged();
    }
    m_resizeThrottle->start();
}

void OverviewWaveformItem::onTrackEjected()
{
    if (m_engine && m_engine->getTrackData())
        disconnect(m_engine->getTrackData(), nullptr, this, nullptr);
    m_frameCache = QImage();
    refreshStemOverlay();
    update();
}

void OverviewWaveformItem::onTrackLoaded()
{
    m_frameCache = QImage();
    refreshStemOverlay();

    if (!m_engine || !m_engine->hasTrack() || !m_engine->getTrackData()) {
        update();
        return;
    }

    auto* td = m_engine->getTrackData();
    connect(td, &TrackData::rgbWaveformUpdated, this, &OverviewWaveformItem::onRgbDataChanged,  Qt::UniqueConnection);
    connect(td, &TrackData::dataCleared,        this, &OverviewWaveformItem::onRgbDataChanged,  Qt::UniqueConnection);
    // Overview arrives once after cache load — repaint immediately when ready.
    connect(td, &TrackData::overviewRgbUpdated, this, &OverviewWaveformItem::onOverviewRgbUpdated, Qt::UniqueConnection);
    update();
}

void OverviewWaveformItem::onRgbDataChanged()
{
    // During progressive analysis rgbWaveformUpdated fires with every new chunk.
    // This item does not render a moving playhead, so transport progress must not
    // trigger a repaint. Throttle analysis updates while paint() still needs to
    // bin the growing full-resolution data.
    // Once overviewRgbUpdated fires, paint() switches to the pre-downsampled path
    // and subsequent calls are O(kOverviewBins), so the throttle becomes a no-op cost.
    if (!m_updateThrottle->isActive())
        m_updateThrottle->start();
}

void OverviewWaveformItem::onOverviewRgbUpdated()
{
    update();
}

void OverviewWaveformItem::refreshStemOverlay()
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

float OverviewWaveformItem::stemAudibleRatio(int x, int w) const
{
    if (!m_stemOverlay || !m_stemOverlay->data || !m_stemOverlay->changesMix() || w <= 0)
        return 1.0f;
    const auto data = m_stemOverlay->data;
    const auto epoch = m_stemOverlay->envelopeEpoch;
    if (m_stemEnergyData != data || m_stemEnergyEpoch != epoch || m_stemEnergy.size() != w) {
        m_stemEnergyData = data;
        m_stemEnergyEpoch = epoch;
        m_stemEnergy.fill({}, w);
        for (int column = 0; column < w; ++column) {
            auto& energy = m_stemEnergy[column];
            if (!data->playbackEnvelopeEnergy(data->length() * column / w,
                                      data->length() * (column + 1) / w, energy))
                energy.fill(0.0f);
        }
    }
    return brockdj::stems::stemAudibleAmplitudeRatio(m_stemEnergy[x], m_stemOverlay->gains);
}

void OverviewWaveformItem::paintColumn(QPainter* painter, int x, float baseline, float barH,
                                       float energy, float audibleRatio,
                                       const waveform_visual::WaveformVisual& visual,
                                       float opacityScale) const
{
    const float maxHeight = m_rectified ? std::max(1.0, height() - 2.0) : height() * 0.5;
    const auto bottom = [&](float radius) { return m_rectified ? baseline : baseline + radius; };
    const bool rgb = waveform_visual::normalizeStyle(m_renderStyle) == waveform_visual::WaveformRenderStyle::Rgb;
    if (audibleRatio < 1.0f) {
        QColor ghost = kMutedStemGrey;
        ghost.setAlphaF(ghost.alphaF() * std::clamp((1.0f - audibleRatio) * 8.0f, 0.0f, 1.0f));
        painter->fillRect(QRectF(x, baseline - barH, 1.0, bottom(barH) - baseline + barH), ghost);
        if (rgb) {
            barH *= audibleRatio;
        } else {
            const float fullAmplitude = waveform_visual::logarithmicAmplitude(energy);
            const float audibleAmplitude = waveform_visual::logarithmicAmplitude(energy * audibleRatio);
            barH = fullAmplitude > 0.0f ? barH * audibleAmplitude / fullAmplitude : 0.0f;
        }
    }
    paintVisualColumn(painter, x, baseline - barH, bottom(barH), visual,
                      baseline, maxHeight, m_rectified, audibleRatio, opacityScale);
}

void OverviewWaveformItem::onHotCuesChanged()
{
    // Cue pins must jump immediately — bypass the throttle.
    update();
}

void OverviewWaveformItem::paintCompactOverview(QPainter* painter,
                                           const QVector<TrackData::RgbWaveformFrame>& frames,
                                           int frameCount, int drawWidth, int w, int h)
{
    const float baseline = m_rectified ? h - 1.0f : h * 0.5f;
    const float maxBarH = m_rectified ? std::max(1, h - 2) : h * 0.5f;
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setPen(Qt::NoPen);

    const auto style = waveform_visual::normalizeStyle(m_renderStyle);
    const waveform_visual::EqProjection eq({float(m_engine->eqLow()), float(m_engine->eqMid()),
                                             float(m_engine->eqHigh())});
    const bool rgb = style == waveform_visual::WaveformRenderStyle::Rgb;
    frameCount = std::min(frameCount, static_cast<int>(frames.size()));
    if (frameCount <= 0 || drawWidth <= 0)
        return;

    const double framesPerPixel = static_cast<double>(frameCount) / drawWidth;
    for (int x = 0; x < drawWidth; ++x) {
        float peak = 0.0f;
        waveform_visual::BandPower power;
        const auto add = [&](int index, double weight) {
            const auto& frame = frames[index];
            power.add({frame.bass, frame.mid, frame.treble, frame.rms}, weight);
        };

        if (m_rectified && rgb && framesPerPixel < 1.0) {
            // Centre each analysis sample in its interval. Linear sampling
            // avoids repeating identical columns on wide overview strips.
            const double position = std::clamp((x + 0.5) * framesPerPixel - 0.5,
                                               0.0, frameCount - 1.0);
            const int left = static_cast<int>(position);
            const int right = std::min(left + 1, frameCount - 1);
            const float fraction = static_cast<float>(position - left);
            add(left, 1.0f - fraction);
            add(right, fraction);
            peak = std::lerp(frames[left].peak, frames[right].peak, fraction);
        } else {
            const double first = x * framesPerPixel;
            const double last = (x + 1) * framesPerPixel;
            for (int index = static_cast<int>(first); index < frameCount && index < last; ++index) {
                const double overlap = std::min(last, index + 1.0) - std::max(first, static_cast<double>(index));
                add(index, overlap);
                peak = std::max(peak, frames[index].peak);
            }
        }
        auto bands = power.amplitudes();
        if (style == waveform_visual::WaveformRenderStyle::EqColor)
            peak = std::min(1.f, peak * eq.apply(bands));
        const float energy = waveform_visual::foldedEnergy(bands.rms, peak);
        if (energy <= 0.0f)
            continue;
        const float barH = overviewAmplitude(m_rectified, rgb, peak, bands.rms, energy) * maxBarH;
        const auto visual = waveform_visual::map(style, bands);
        paintColumn(painter, x, baseline, barH, energy,
                    drawWidth == w ? stemAudibleRatio(x, w) : 1.0f, visual, 0.95f);
    }
}

void OverviewWaveformItem::paintCompactOverviewLines(QPainter* painter,
                                                const WaveformLineStoreSnapshot& snapshot,
                                                int w, int h)
{
    if (!snapshot.chunks || snapshot.totalLineCount == 0)
        return;
    if (m_lineOverviewTrackGeneration == snapshot.trackGeneration
        && m_lineOverviewDataGeneration == snapshot.dataGeneration
        && m_lineOverviewSize == QSize(w, h) && m_lineOverviewStyle == m_renderStyle) {
        paintPreparedOverviewLines(painter, w, h);
        return;
    }
    m_overviewHeights.resize(w);
    m_overviewVisuals.resize(w);
    m_overviewEnergies.resize(w);
    std::fill(m_overviewHeights.begin(), m_overviewHeights.end(), 0.0f);

    const auto lineAt = [&snapshot](std::uint32_t index) -> const WaveformLine* {
        const auto chunk = snapshot.chunkAt(index / snapshot.chunkSize);
        if (!chunk || !chunk->lines) return nullptr;
        const auto local = index - chunk->firstLineIndex;
        return local < chunk->lines->size() ? &(*chunk->lines)[local] : nullptr;
    };

    const auto style = waveform_visual::normalizeStyle(m_renderStyle);
    const waveform_visual::EqProjection eq({float(m_engine->eqLow()), float(m_engine->eqMid()),
                                             float(m_engine->eqHigh())});
    const bool rgb = style == waveform_visual::WaveformRenderStyle::Rgb;
    const float maxBarH = static_cast<float>(h - 2);
    for (int x = 0; x < w; ++x) {
        const auto begin = static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * snapshot.totalLineCount) / w);
        const auto end = std::max(begin + 1u, static_cast<std::uint32_t>(
            (static_cast<std::uint64_t>(x + 1) * snapshot.totalLineCount) / w));
        float peakAmplitude = 0.0f;
        waveform_visual::BandPower power;
        constexpr float scale = 1.0f / 255.0f;
        for (auto index = begin; index < std::min(end, snapshot.totalLineCount); ++index) {
            const auto* line = lineAt(index);
            if (!line || !(line->flags & waveform_line_flags::kAvailable))
                continue;
            const auto magnitude = std::max(-static_cast<int>(line->minimum),
                                            static_cast<int>(line->maximum));
            peakAmplitude = std::max(peakAmplitude, magnitude / 32767.0f);
            power.add({line->bass * scale, line->mid * scale,
                       line->treble * scale, line->rms * scale});
        }
        if (power.count == 0.0)
            continue;
        auto bands = power.amplitudes();
        if (style == waveform_visual::WaveformRenderStyle::EqColor)
            peakAmplitude = std::min(1.f, peakAmplitude * eq.apply(bands));
        const float energy = waveform_visual::foldedEnergy(bands.rms, peakAmplitude);
        m_overviewHeights[x] = overviewAmplitude(true, rgb, peakAmplitude, bands.rms, energy) * maxBarH;
        m_overviewEnergies[x] = energy;
        const auto visual = waveform_visual::map(style, bands);
        m_overviewVisuals[x] = visual;
    }

    m_lineOverviewTrackGeneration = snapshot.trackGeneration;
    m_lineOverviewDataGeneration = snapshot.dataGeneration;
    m_lineOverviewSize = QSize(w, h);
    m_lineOverviewStyle = m_renderStyle;
    paintPreparedOverviewLines(painter, w, h);
}

void OverviewWaveformItem::paintPreparedOverviewLines(QPainter* painter, int w, int h)
{
    const float baseline = static_cast<float>(h - 1);
    painter->setRenderHint(QPainter::Antialiasing, true);
    painter->setBrush(Qt::NoBrush);
    for (int x = 0; x < w; ++x) {
        const float barH = m_overviewHeights[x];
        if (barH <= 0.0f) continue;
        paintColumn(painter, x, baseline, barH, m_overviewEnergies[x],
                    stemAudibleRatio(x, w), m_overviewVisuals[x], 0.92f);
    }
}

void OverviewWaveformItem::paint(QPainter* painter)
{
    const int w = std::max(1, static_cast<int>(width()));
    const int h = std::max(1, static_cast<int>(height()));

    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const QSize physicalSize(static_cast<int>(std::ceil(w * dpr)), static_cast<int>(std::ceil(h * dpr)));
    const auto cacheMatches = [&] {
        return m_frameCache.size() == physicalSize && m_frameCache.devicePixelRatio() == dpr;
    };
    const auto clearCache = [&] {
        if (!cacheMatches()) {
            m_frameCache = QImage(physicalSize, QImage::Format_ARGB32_Premultiplied);
            m_frameCache.setDevicePixelRatio(dpr);
        }
        m_frameCache.fill(Qt::transparent);
    };

    if (!m_engine || !m_engine->hasTrack() || !m_engine->getTrackData()) {
        if (cacheMatches())
            painter->drawImage(0, 0, m_frameCache);
        return;
    }

    auto* td = m_engine->getTrackData();
    const auto overviewSnapshot = td->getOverviewRgbSnapshot();
    const bool hasOverview = overviewSnapshot && !overviewSnapshot->isEmpty();
    const auto lineSnapshot = td->getWaveformLineStoreSnapshot();

    // The quick full-track overview is intentionally authoritative while
    // analysis is running.  Switching to a sparse line-store snapshot halfway
    // through analysis used to make the overview jump into a flat block.
    //
    if (m_rectified && !hasOverview
        && lineSnapshot && lineSnapshot->totalLineCount > 0) {
        clearCache();
        QPainter cachePainter(&m_frameCache);
        paintCompactOverviewLines(&cachePainter, *lineSnapshot, w, h);
        cachePainter.end();
        painter->drawImage(0, 0, m_frameCache);
        paintCueMarkers(painter, w, h);
        return;
    }

    int ovrProcessed = 0;
    const QVector<TrackData::RgbWaveformFrame> progressiveOvr =
        hasOverview ? QVector<TrackData::RgbWaveformFrame>()
                    : td->getProgressiveOvrData(&ovrProcessed);

    const QVector<TrackData::RgbWaveformFrame>& frames = hasOverview
        ? *overviewSnapshot : progressiveOvr;
    if (frames.isEmpty()) {
        if (cacheMatches())
            painter->drawImage(0, 0, m_frameCache);
        paintCueMarkers(painter, w, h);
        return;
    }

    const int totalExpected  = hasOverview
        ? frames.size()
        : TrackData::kProgressiveBins;
    const int analyzedFrames = hasOverview
        ? frames.size()
        : std::clamp(
            static_cast<int>((static_cast<int64_t>(ovrProcessed) * TrackData::kProgressiveBins)
                             / std::max(1, td->getTotalExpected())),
            0, TrackData::kProgressiveBins);

    const int drawWidth = hasOverview ? w : std::clamp(
        static_cast<int>(std::llround(static_cast<double>(analyzedFrames)
                                     / totalExpected * w)), 0, w);
    clearCache();
    QPainter cachePainter(&m_frameCache);
    paintCompactOverview(&cachePainter, frames, analyzedFrames, drawWidth, w, h);
    cachePainter.end();
    painter->drawImage(0, 0, m_frameCache);

    paintCueMarkers(painter, w, h);
}

void OverviewWaveformItem::paintCueMarkers(QPainter* painter, int w, int h) const
{
    const double durationSec = m_engine->getDuration();
    if (!(durationSec > 0.0))
        return;

    painter->save();
    painter->setRenderHint(QPainter::Antialiasing);
    painter->setRenderHint(QPainter::TextAntialiasing);
    const auto markerX = [=](double seconds) {
        return std::clamp(seconds / durationSec * w, 0.5, w - 0.5);
    };
    const auto [base, tip, halfWidth] = waveform_render::overviewCueCap(static_cast<float>(h));
    const auto drawMarker = [&](double x, const QColor& color, qreal lineWidth) {
        const qreal halfLine = lineWidth * 0.5;
        painter->setPen(Qt::NoPen);
        painter->setBrush(color);
        if (halfWidth > halfLine) {
            const qreal shoulder = tip + (base - tip) * halfLine / halfWidth;
            const QPointF shape[] = {{x - halfLine, 0.0}, {x + halfLine, 0.0},
                {x + halfLine, shoulder}, {x + halfWidth, base},
                {x - halfWidth, base}, {x - halfLine, shoulder}};
            painter->drawPolygon(shape, 6);
        } else {
            painter->drawRect(QRectF(x - halfLine, 0.0, lineWidth, h));
        }
    };

    const double mainCue = m_engine->mainCueSec();
    if (std::isfinite(mainCue) && mainCue >= 0.0)
        drawMarker(markerX(mainCue), QColor("#f2b134"), 1.5);

    struct Badge { qreal x; QColor color; int number; };
    std::array<Badge, 8> badges {};
    int count = 0;
    const QVariantList cues = m_engine->hotCues();
    for (const QVariant& v : cues) {
        const QVariantMap m = v.toMap();
        if (!m.value("set").toBool())
            continue;

        const int cueIndex = m.value("index").toInt();
        const double cueSec = m.value("positionSec").toDouble();
        if (!std::isfinite(cueSec))
            continue;
        const qreal x = markerX(cueSec);

        QColor c(m.value("color").toString());
        if (!c.isValid())
            c = QColor("#e04040");
        c.setAlpha(230);

        drawMarker(x, c, m_rectified ? 1.5 : 2.2);
        if (m_numberedCues && count < int(badges.size())) {
            badges[count++] = {x, c, cueIndex + 1};
            continue;
        }
        if (m_rectified)
            continue;

        // Top cue badge: same cue color + readable number inside.
        const float badgeW = std::min(20.0f, static_cast<float>(w));
        const float badgeH = 14.0f;
        const qreal badgeX = std::clamp(x - badgeW * 0.5, 0.0, w - qreal(badgeW));
        const QRectF badgeRect(badgeX, 0.0, badgeW, badgeH);

        QColor fill = c;
        fill.setAlpha(245);
        painter->setBrush(fill);
        painter->setPen(QPen(QColor(0, 0, 0, 185), 1.0));
        painter->drawRoundedRect(badgeRect, 2.5, 2.5);

        const int brightness = (fill.red() * 299 + fill.green() * 587 + fill.blue() * 114) / 1000;
        const QColor textColor = (brightness < 145) ? QColor("#f8f8f8") : QColor("#111111");
        painter->setPen(textColor);

        QFont f = painter->font();
        f.setBold(true);
        f.setPixelSize(9);
        painter->setFont(f);
        painter->drawText(badgeRect, Qt::AlignCenter, QString::number(cueIndex + 1));
    }
    // Place labels after all stems so a neighbouring line cannot mask a digit.
    // Reserve room on the right for the remaining labels, including at EOF.
    if (count > 0) {
        std::sort(badges.begin(), badges.begin() + count, [](const Badge& a, const Badge& b) {
            return a.x == b.x ? a.number < b.number : a.x < b.x;
        });
        const int side = std::min({15, h, w / count - 1});
        int next = 0;
        for (int i = 0; i < count && side >= 10; ++i) {
            const auto& badge = badges[i];
            const int limit = w - (count - i) * (side + 1);
            const int left = std::clamp(qRound(badge.x) + 2, next, limit);
            waveform_render::drawCueNumber(*painter, QRectF(left, 0, side, side), badge.color, badge.number);
            next = left + side + 1;
        }
    }
    painter->restore();
}
