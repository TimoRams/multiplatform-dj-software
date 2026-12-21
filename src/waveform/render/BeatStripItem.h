#pragma once

#include <QColor>
#include <QPointer>
#include <QQuickPaintedItem>
#include <QtQml/qqml.h>

#include "deck/DjEngine.h"
#include "link/brock/BrockLinkRemoteDeck.h"
#include "waveform/render/WaveformMotion.h"

// CDJ-style beat ruler: one thin strip per deck that scrolls with the same
// timeline as the deck's waveform (same playhead, same pixels per second) and
// shows beat ticks, taller downbeat ticks and bar numbers. Stacking one strip
// per deck above the waveforms makes phase offsets between decks readable.
class BeatStripItem : public QQuickPaintedItem
{
    Q_OBJECT
    Q_PROPERTY(DjEngine* engine READ engine WRITE setEngine NOTIFY engineChanged)
    // Deck of another BROCKDJ instance; takes precedence over `engine`.
    Q_PROPERTY(BrockLinkRemoteDeck* remote READ remote WRITE setRemote NOTIFY remoteChanged)
    Q_PROPERTY(double visibleBeats MEMBER m_visibleBeats NOTIFY styleChanged)
    Q_PROPERTY(QColor accentColor MEMBER m_accent NOTIFY styleChanged)
    Q_PROPERTY(QColor backgroundColor MEMBER m_background NOTIFY styleChanged)
    QML_ELEMENT

public:
    explicit BeatStripItem(QQuickItem* parent = nullptr);

    [[nodiscard]] DjEngine* engine() const { return m_engine.data(); }
    void setEngine(DjEngine* engine);
    [[nodiscard]] BrockLinkRemoteDeck* remote() const { return m_remote.data(); }
    void setRemote(BrockLinkRemoteDeck* remote);

    // Driven by the same frame tick as the waveform it sits above.
    Q_INVOKABLE void requestUpdate() { update(); }

    void paint(QPainter* painter) override;

signals:
    void engineChanged();
    void remoteChanged();
    void styleChanged();

private:
    QPointer<DjEngine> m_engine;
    QPointer<BrockLinkRemoteDeck> m_remote;
    double m_visibleBeats = 16.0;
    QColor m_accent{80, 160, 255};
    QColor m_background{16, 17, 20};
    waveform_render::WaveformMotion m_motion;
};
