#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QTimer>
#include <QVariantMap>

#include <array>

class BrockLinkManager;
class BrockLinkRemoteDeck;
class DjEngine;

// A computer that plays no audio (set up as "remote") still shows the decks of the audio
// computer: the track a remote deck has loaded is fetched from that computer once (together
// with its analysis, so nothing is analysed or stored here) and loaded read-only into the local
// deck of the same player slot, whose playhead then follows the remote deck. The local decks
// never make a sound.
class BrockLinkMirror : public QObject
{
    Q_OBJECT

public:
    BrockLinkMirror(BrockLinkManager* link, std::array<DjEngine*, 4> decks, QObject* parent = nullptr);

    // Request for DjEngine::loadExternalTrack: a file of a linked player played with its analysis.
    static QVariantMap externalRequest(const QVariantMap& analysis, const QString& localPath,
                                       const QString& instanceId, const QString& remotePath);

private:
    struct Slot {
        bool pending = false;
        quint64 requestedGeneration = 0;
        quint64 loadedGeneration = 0;
        QString instanceId;
        QString path;
        QVariantMap analysis;
        QElapsedTimer attempt;
        bool everTried = false;
        bool loadedHere = false;
    };

    [[nodiscard]] bool active() const;
    [[nodiscard]] BrockLinkRemoteDeck* remoteFor(int slot) const;
    void check();
    void follow();
    void release();
    int pendingSlot(const QString& instanceId, const QString& path) const;

    BrockLinkManager* m_link;
    std::array<DjEngine*, 4> m_decks;
    std::array<Slot, 4> m_slots;
    QTimer m_checkTimer;
    QTimer m_followTimer;
    bool m_wasActive = false;
};
