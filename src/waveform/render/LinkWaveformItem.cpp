#include "LinkWaveformItem.h"

#include <QFont>
#include <QPainter>

#include <algorithm>
#include <cmath>

#include "waveform/WaveformVisualStyle.h"
#include "deck/PhraseCounter.h"

LinkWaveformItem::LinkWaveformItem(QQuickItem* parent)
    : QQuickPaintedItem(parent)
{
    setAntialiasing(false);
    setOpaquePainting(true);
    connect(this, &LinkWaveformItem::styleChanged, this, [this] { update(); });
}

void LinkWaveformItem::setRemote(BrockLinkRemoteDeck* remote)
{
    if (m_remote == remote)
        return;
    m_remote = remote;
    m_sourceSize = -1;
    emit remoteChanged();
    update();
}

void LinkWaveformItem::refreshData()
{
    const bool has = m_remote && m_remote->hasWaveform();
    const qsizetype size = has ? m_remote->waveform().size() : 0;
    const quint64 generation = m_remote ? m_remote->trackGeneration() : 0;
    if (size == m_sourceSize && generation == m_sourceGeneration)
        return;
    m_sourceSize = size;
    m_sourceGeneration = generation;
    m_points.clear();
    if (has) {
        const QByteArray raw = qUncompress(m_remote->waveform());
        if (raw.size() >= 10 && raw.startsWith("BWV2")) {
            const auto* b = reinterpret_cast<const unsigned char*>(raw.constData());
            const int pps = b[4] | (b[5] << 8);
            const quint32 count = quint32(b[6]) | (quint32(b[7]) << 8) | (quint32(b[8]) << 16) | (quint32(b[9]) << 24);
            if (pps > 0 && qsizetype(count) * 8 == raw.size() - 10) {
                m_pointsPerSecond = pps;
                m_points = raw.mid(10);
            }
        }
    }
    const bool ready = !m_points.isEmpty();
    if (ready != m_ready) {
        m_ready = ready;
        emit readyChanged();
    }
}

void LinkWaveformItem::paint(QPainter* painter)
{
    const QRectF bounds(0, 0, width(), height());
    painter->fillRect(bounds, m_background);
    if (bounds.isEmpty())
        return;
    refreshData();
    const double playheadX = std::floor(bounds.width() * 0.5);
    if (m_remote && m_remote->hasTrack() && m_visibleSeconds > 0.0) {
        const double position = m_remote->displayPositionNow();
        const double pps = bounds.width() / m_visibleSeconds;
        const double mid = bounds.height() * 0.5;
        if (m_ready) {
            const auto style = waveform_visual::normalizeStyle(m_renderStyle);
            const bool rgb = style == waveform_visual::WaveformRenderStyle::Rgb;
            const auto* data = reinterpret_cast<const unsigned char*>(m_points.constData());
            const qsizetype count = m_points.size() / 8;
            constexpr float unit = 1.0f / 255.0f;
            for (int x = 0; x < int(bounds.width()); ++x) {
                const double sec = position + (x - playheadX) / pps;
                const double secNext = position + (x + 1 - playheadX) / pps;
                qsizetype from = qsizetype(std::floor(sec * m_pointsPerSecond));
                qsizetype to = std::max(from + 1, qsizetype(std::ceil(secNext * m_pointsPerSecond)));
                if (to <= 0 || from >= count)
                    continue;
                from = std::max<qsizetype>(0, from);
                to = std::min(count, to);
                float peak = 0.0f;
                waveform_visual::BandPower power;
                for (qsizetype i = from; i < to; ++i) {
                    const unsigned char* p = data + i * 8;
                    const int low = static_cast<qint16>(p[0] | (p[1] << 8));
                    const int high = static_cast<qint16>(p[2] | (p[3] << 8));
                    peak = std::max(peak, std::max(-low, high) / 32767.0f);
                    power.add({p[5] * unit, p[6] * unit, p[7] * unit, p[4] * unit});
                }
                const auto bands = power.amplitudes();
                const float energy = waveform_visual::foldedEnergy(bands.rms, peak);
                if (energy <= 0.0f)
                    continue;
                const auto visual = waveform_visual::map(style, bands);
                const double amplitude = rgb ? peak : waveform_visual::logarithmicAmplitude(energy);
                double top = mid - amplitude * mid;
                double bottom = mid + amplitude * mid;
                if (!rgb && bottom - top < 1.0) {
                    top = mid - 0.5;
                    bottom = mid + 0.5;
                }
                waveform_visual::drawLayers(visual, top, bottom, mid, mid, false, false, 1.0f,
                    [&](const auto& layer, double begin, double end) {
                        QColor color(layer.color[0], layer.color[1], layer.color[2]);
                        color.setAlphaF(std::clamp(layer.opacity, 0.0f, 1.0f));
                        painter->fillRect(QRectF(x, begin, 1, std::max(1.0, end - begin)), color);
                    });
            }
        }
        // Beat grid of the deck: its regular grid anchored at the reported downbeat.
        const double bpm = m_remote->trackBpm();
        if (bpm > 0.0 && std::isfinite(bpm)) {
            const double period = 60.0 / bpm;
            const double anchor = m_remote->downbeatSec();
            const double leftSec = position - playheadX / pps;
            const double rightSec = position + (bounds.width() - playheadX) / pps;
            const long first = static_cast<long>(std::floor((leftSec - 1.0 - anchor) / period));
            const long last = static_cast<long>(std::ceil((rightSec + 1.0 - anchor) / period));
            QFont font = painter->font();
            font.setPixelSize(std::max(7, int(bounds.height() * 0.2)));
            font.setBold(true);
            painter->setFont(font);
            double lastLabelRight = -1e9;
            for (long n = first; n <= last; ++n) {
                const double x = std::round(playheadX + (anchor + double(n) * period - position) * pps);
                if (x < -40 || x > bounds.width() + 40)
                    continue;
                const long inBar = ((n % 4) + 4) % 4;
                if (inBar == 0) {
                    painter->fillRect(QRectF(x - 1, 0, 2, bounds.height()), QColor(255, 255, 255, 200));
                    const int bar = m_remote->downbeatBar() + static_cast<int>((n - inBar) / 4);
                    const QString label = QString::number(brockdj::phrase::displayBar(bar));
                    const QRectF textRect(x + 4, 2, 40, bounds.height() - 2);
                    if (textRect.left() > lastLabelRight + 4) {
                        painter->setPen(QColor(255, 255, 255, 220));
                        painter->drawText(textRect, Qt::AlignLeft | Qt::AlignTop, label);
                        lastLabelRight = textRect.left() + painter->fontMetrics().horizontalAdvance(label);
                    }
                } else {
                    painter->fillRect(QRectF(x, 0, 1, bounds.height()), QColor(200, 210, 223, 90));
                }
            }
        }
    }
    painter->fillRect(QRectF(playheadX - 1, 0, 2, bounds.height()), m_accent);
}
