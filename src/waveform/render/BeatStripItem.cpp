#include "BeatStripItem.h"

#include <QFont>
#include <QPainter>
#include <QQuickWindow>
#include <QScreen>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "TrackData.h"
#include "deck/PhraseCounter.h"

BeatStripItem::BeatStripItem(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(false);
    setOpaquePainting(true);
    connect(this, &BeatStripItem::styleChanged, this, [this] { update(); });
}

void BeatStripItem::setEngine(DjEngine* engine)
{
    if (m_engine == engine)
        return;
    m_engine = engine;
    m_motion = {};
    emit engineChanged();
    update();
}

void BeatStripItem::setRemote(BrockLinkRemoteDeck* remote)
{
    if (m_remote == remote)
        return;
    m_remote = remote;
    m_motion = {};
    emit remoteChanged();
    update();
}

void BeatStripItem::paint(QPainter* painter)
{
    const QRectF bounds(0, 0, width(), height());
    painter->fillRect(bounds, m_background);
    if (bounds.isEmpty())
        return;

    const double playheadX = std::floor(bounds.width() * 0.5);
    painter->setPen(Qt::NoPen);

    struct Tick { double sec; bool down; int bar; };
    std::vector<Tick> ticks;
    double position = 0.0;
    double bpm = 0.0;

    auto* remote = m_remote.data();
    auto* engine = m_engine.data();
    TrackData* track = !remote && engine ? engine->getTrackData() : nullptr;
    if (remote && remote->hasTrack()) {
        bpm = remote->trackBpm();
        position = remote->displayPositionNow();
    } else if (track) {
        bpm = track->getBpm();
        // Same presentation-clock smoothing as the waveform so ticks do not
        // drift against it while playing.
        position = engine->getVisualPosition();
        const auto* clock = engine->displayPresentationClock();
        if (clock && engine->isPlaying() && !engine->isScratchVisualActive()
            && !engine->fastSearchActive()) {
            const double now = std::chrono::duration<double>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            const auto* screen = window() ? window()->screen() : nullptr;
            position = m_motion.advance(position, now,
                                        screen ? screen->refreshRate() : 0.0,
                                        clock->snapshot());
        } else {
            m_motion = {};
        }
    }

    // Fixed beat window, independent of waveform zoom and pitch: the strip
    // always spans m_visibleBeats beats of the track's own grid.
    const double pps = bpm > 0.0 && std::isfinite(bpm)
        ? bounds.width() / (m_visibleBeats * 60.0 / bpm) : 0.0;
    if (pps > 0.0 && std::isfinite(pps) && (track || remote)) {
        const double leftSec = position - playheadX / pps;
        const double rightSec = position + (bounds.width() - playheadX) / pps;
        if (remote) {
            // Regular grid anchored at the peer's reported downbeat.
            const double period = 60.0 / bpm;
            const double anchor = remote->downbeatSec();
            const long first = static_cast<long>(std::floor((leftSec - 1.0 - anchor) / period));
            const long last = static_cast<long>(std::ceil((rightSec + 1.0 - anchor) / period));
            for (long n = first; n <= last; ++n) {
                const long inBar = ((n % 4) + 4) % 4;
                const long barOffset = (n - inBar) / 4;
                ticks.push_back({anchor + static_cast<double>(n) * period, inBar == 0,
                                 remote->downbeatBar() + static_cast<int>(barOffset)});
            }
        } else {
            const auto snapshot = track->getBeatGridSnapshot();
            const auto& grid = *snapshot;
            auto it = std::lower_bound(grid.cbegin(), grid.cend(), leftSec - 1.0,
                [](const TrackData::BeatMarker& m, double s) { return m.positionSec < s; });
            for (; it != grid.cend() && it->positionSec <= rightSec + 1.0; ++it)
                ticks.push_back({it->positionSec, it->isDownbeat || it->beatInBar == 1,
                                 it->barNumber});
        }

        const double h = bounds.height();
        QFont font = painter->font();
        font.setPixelSize(std::max(7, int(h * 0.42)));
        font.setBold(true);
        painter->setFont(font);
        double lastLabelRight = -1e9;
        for (const auto& tick : ticks) {
            const double x = std::round(playheadX + (tick.sec - position) * pps);
            if (x < -40 || x > bounds.width() + 40)
                continue;
            if (tick.down) {
                painter->fillRect(QRectF(x - 1, 0, 2, h), QColor(255, 255, 255, 235));
                // Stored bar numbers are contiguous (..., -1, 0, 1); the DJ-facing count has no
                // zero: -2, -1, 1, 2, ... (same as the waveform and the deck display).
                const QString label = QString::number(brockdj::phrase::displayBar(tick.bar));
                const QRectF textRect(x + 4, 2, 40, h - 2);
                if (textRect.left() > lastLabelRight + 4) {
                    painter->setPen(QColor(255, 255, 255, 220));
                    painter->drawText(textRect, Qt::AlignLeft | Qt::AlignTop, label);
                    painter->setPen(Qt::NoPen);
                    lastLabelRight = textRect.left()
                        + painter->fontMetrics().horizontalAdvance(label);
                }
            } else {
                painter->fillRect(QRectF(x, 0, 1, h), QColor(200, 210, 223, 110));
            }
        }
    }

    painter->fillRect(QRectF(playheadX - 1, 0, 2, bounds.height()), m_accent);
}
