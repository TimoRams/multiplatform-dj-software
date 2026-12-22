#include "BrockLinkMirror.h"

#include <QDebug>

#include <algorithm>
#include <cmath>

#include "BrockLinkManager.h"
#include "BrockLinkRemoteDeck.h"
#include "deck/DjEngine.h"

namespace {
// The mirror's own loads must not be taken over by the load sink of a computer without audio.
struct MirrorLoading {
    explicit MirrorLoading(DjEngine* engine) : engine(engine) { engine->setLinkMirrorLoading(true); }
    ~MirrorLoading() { engine->setLinkMirrorLoading(false); }
    DjEngine* engine;
};
} // namespace

BrockLinkMirror::BrockLinkMirror(BrockLinkManager* link, std::array<DjEngine*, 4> decks, QObject* parent)
    : QObject(parent), m_link(link), m_decks(decks)
{
    m_checkTimer.setInterval(500);
    connect(&m_checkTimer, &QTimer::timeout, this, &BrockLinkMirror::check);
    m_checkTimer.start();
    m_followTimer.setInterval(16);
    m_followTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_followTimer, &QTimer::timeout, this, &BrockLinkMirror::follow);
    m_followTimer.start();

    connect(link, &BrockLinkManager::peerDeckPath, this,
            [this](const QString& instance, int slot, const QString& path) {
                if (slot < 0 || slot > 3 || !m_slots[slot].pending || m_slots[slot].instanceId != instance)
                    return;
                m_slots[slot].path = path;
                m_link->requestTrackAnalysis(instance, path);
            });
    connect(link, &BrockLinkManager::peerDeckPathFailed, this, [this](const QString& instance, int slot) {
        if (slot >= 0 && slot <= 3 && m_slots[slot].instanceId == instance)
            m_slots[slot].pending = false;
    });
    connect(link, &BrockLinkManager::peerAnalysisReady, this,
            [this](const QString& instance, const QString& path, const QVariantMap& analysis) {
                const int slot = pendingSlot(instance, path);
                if (slot < 0)
                    return;
                m_slots[slot].analysis = analysis;
                m_link->requestTrackFile(instance, path);
            });
    connect(link, &BrockLinkManager::peerAnalysisFailed, this,
            [this](const QString& instance, const QString& path, const QString&) {
                const int slot = pendingSlot(instance, path);
                if (slot < 0)
                    return;
                m_slots[slot].analysis.clear();
                m_link->requestTrackFile(instance, path);
            });
    connect(link, &BrockLinkManager::peerTrackFailed, this,
            [this](const QString& instance, const QString& path, const QString&) {
                const int slot = pendingSlot(instance, path);
                if (slot >= 0)
                    m_slots[slot].pending = false;
            });
    connect(link, &BrockLinkManager::peerTrackFetched, this,
            [this](const QString& instance, const QString& path, const QString& local) {
                const int slot = pendingSlot(instance, path);
                if (slot < 0 || !m_decks[slot])
                    return;
                auto& state = m_slots[slot];
                state.pending = false;
                state.loadedGeneration = state.requestedGeneration;
                state.loadedHere = true;
                const MirrorLoading mirrorLoading(m_decks[slot]);
                if (state.analysis.value(QStringLiteral("beats")).toList().isEmpty())
                    m_decks[slot]->loadTrack(local);
                else
                    m_decks[slot]->loadExternalTrack(externalRequest(state.analysis, local, instance, path));
                qInfo().noquote() << "[BrockLink] showing deck" << QChar(u'A' + slot) << "of the audio computer";
            });
}

QVariantMap BrockLinkMirror::externalRequest(const QVariantMap& analysis, const QString& localPath,
                                             const QString& instanceId, const QString& remotePath)
{
    QVariantMap request = analysis;
    request.insert(QStringLiteral("sourceType"), QStringLiteral("brockLink"));
    request.insert(QStringLiteral("readOnlyExternal"), true);
    request.insert(QStringLiteral("filePath"), localPath);
    request.insert(QStringLiteral("sourceId"), QStringLiteral("link:") + instanceId);
    request.insert(QStringLiteral("trackId"), QStringLiteral("link:") + instanceId + QLatin1Char(':') + remotePath);
    return request;
}

bool BrockLinkMirror::active() const
{
    return m_link && m_link->enabled() && m_link->controllerOnly();
}

BrockLinkRemoteDeck* BrockLinkMirror::remoteFor(int slot) const
{
    for (const QVariant& value : m_link->remoteDecks()) {
        const auto entry = value.toMap();
        if (entry.value(QStringLiteral("slot")).toInt() == slot)
            return qobject_cast<BrockLinkRemoteDeck*>(entry.value(QStringLiteral("deck")).value<QObject*>());
    }
    return nullptr;
}

int BrockLinkMirror::pendingSlot(const QString& instanceId, const QString& path) const
{
    for (int i = 0; i < 4; ++i)
        if (m_slots[i].pending && m_slots[i].instanceId == instanceId && m_slots[i].path == path)
            return i;
    return -1;
}

void BrockLinkMirror::release()
{
    for (int i = 0; i < 4; ++i) {
        if (m_decks[i])
            m_decks[i]->setLinkMirrorPlaying(false);
        if (m_slots[i].loadedHere && m_decks[i]) {
            const MirrorLoading mirrorLoading(m_decks[i]);
            m_decks[i]->ejectTrack();
        }
        m_slots[i] = {};
    }
}

void BrockLinkMirror::check()
{
    const bool on = active();
    if (!on) {
        if (m_wasActive)
            release();
        m_wasActive = false;
        return;
    }
    m_wasActive = true;
    for (int slot = 0; slot < 4; ++slot) {
        auto& state = m_slots[slot];
        auto* remote = remoteFor(slot);
        if (!m_decks[slot] || !remote)
            continue;
        if (state.pending && state.attempt.isValid() && state.attempt.elapsed() > 20000)
            state.pending = false; // a datagram or transfer got lost: ask again
        if (!remote->hasTrack()) {
            if (state.loadedHere) {
                m_decks[slot]->ejectTrack();
                state.loadedHere = false;
            }
            state.loadedGeneration = 0;
            continue;
        }
        if (state.pending || state.loadedGeneration == remote->trackGeneration())
            continue;
        if (state.everTried && state.requestedGeneration == remote->trackGeneration()
            && state.attempt.elapsed() < 4000)
            continue;
        state.pending = true;
        state.everTried = true;
        state.requestedGeneration = remote->trackGeneration();
        state.instanceId = remote->instanceId();
        state.path.clear();
        state.analysis.clear();
        state.attempt.start();
        m_link->requestDeckPath(state.instanceId, slot);
    }
}

void BrockLinkMirror::follow()
{
    if (!active())
        return;
    for (int slot = 0; slot < 4; ++slot) {
        auto* engine = m_decks[slot];
        auto& state = m_slots[slot];
        if (!engine || !state.loadedHere)
            continue;
        // The mirror deck runs along with the audio computer's deck (silently: this computer's
        // output is muted), so play/pause, the playhead and the waveform match what is heard there.
        engine->setLinkMirrorPlaying(true);
        auto* remote = remoteFor(slot);
        if (!remote || !remote->hasTrack() || state.loadedGeneration != remote->trackGeneration()) {
            if (engine->isPlaying())
                engine->pause();
            continue;
        }
        const bool remotePlaying = remote->playing();
        if (remotePlaying && !engine->isPlaying())
            engine->play();
        else if (!remotePlaying && engine->isPlaying())
            engine->pause();
        const double duration = engine->getDuration();
        if (!(duration > 0.0))
            continue;
        const double target = std::clamp(remote->positionNow(), 0.0, duration);
        if (std::abs(target - engine->getVisualPosition()) > (remotePlaying ? 0.03 : 0.004))
            engine->setPosition(static_cast<float>(target / duration));
    }
}
