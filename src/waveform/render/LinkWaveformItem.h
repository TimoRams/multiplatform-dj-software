#pragma once

#include <QByteArray>
#include <QColor>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QtQml/qqml.h>

#include "link/brock/BrockLinkRemoteDeck.h"

// Scrolling waveform of a deck of another BROCKDJ computer, drawn from the compact overview that
// computer sent over the link (brocklink::buildWaveformOverview) and that deck's playhead.
class LinkWaveformItem : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(BrockLinkRemoteDeck* remote READ remote WRITE setRemote NOTIFY remoteChanged)
    Q_PROPERTY(double visibleSeconds MEMBER m_visibleSeconds NOTIFY styleChanged)
    Q_PROPERTY(int renderStyle MEMBER m_renderStyle NOTIFY styleChanged)
    Q_PROPERTY(QColor accentColor MEMBER m_accent NOTIFY styleChanged)
    Q_PROPERTY(QColor backgroundColor MEMBER m_background NOTIFY styleChanged)
    // True once the waveform of the current track has arrived.
    Q_PROPERTY(bool ready READ ready NOTIFY readyChanged)
    QML_ELEMENT

public:
    explicit LinkWaveformItem(QQuickItem* parent = nullptr);

    [[nodiscard]] BrockLinkRemoteDeck* remote() const { return m_remote.data(); }
    void setRemote(BrockLinkRemoteDeck* remote);
    [[nodiscard]] bool ready() const { return m_ready; }
    Q_INVOKABLE void requestUpdate() { update(); }

    void paint(QPainter* painter) override;

signals:
    void remoteChanged();
    void styleChanged();
    void readyChanged();

private:
    void refreshData();

    QPointer<BrockLinkRemoteDeck> m_remote;
    double m_visibleSeconds = 8.0;
    int m_renderStyle = 0;
    QColor m_accent{80, 160, 255};
    QColor m_background{16, 17, 20};
    QByteArray m_points; // 8 bytes per point: min, max (i16), rms, bass, mid, treble
    int m_pointsPerSecond = 600;
    qsizetype m_sourceSize = -1;
    quint64 m_sourceGeneration = 0;
    bool m_ready = false;
};
