#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <algorithm>
#include <QTimer>
#include <QUdpSocket>
#include <QUuid>
#include <QVariantList>

#include <array>
#include <atomic>
#include <functional>
#include <optional>
#include <vector>

#include "link/brock/BrockLinkLogic.h"
#include "link/brock/BrockLinkSecurity.h"
#include "link/brock/BrockLinkRemoteDeck.h"
#include "link/brock/BrockLinkTransfer.h"

// BROCKDJ Link: finds other BROCKDJ instances (LAN or the same machine) over
// UDP multicast, elects the application master, assigns player slots and
// mirrors every shared deck's beat state.
class BrockLinkManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool enabled READ enabled WRITE setEnabled NOTIFY enabledChanged)
    Q_PROPERTY(QString manualRole READ manualRole WRITE setManualRole NOTIFY roleChanged)
    Q_PROPERTY(int slotBase READ slotBase WRITE setSlotBase NOTIFY slotBaseChanged)
    Q_PROPERTY(int deckCount READ deckCount WRITE setDeckCount NOTIFY slotsChanged)
    Q_PROPERTY(QString role READ role NOTIFY roleChanged)
    Q_PROPERTY(QVariantList localSlots READ localSlots NOTIFY slotsChanged)
    Q_PROPERTY(QVariantList remoteDecks READ remoteDecks NOTIFY remoteDecksChanged)
    Q_PROPERTY(QVariantList peers READ peers NOTIFY peersChanged)
    // Every deck of every other computer as a load/control target, known from the peers' hello alone.
    Q_PROPERTY(QVariantList playerTargets READ playerTargets NOTIFY peersChanged)
    Q_PROPERTY(int peerCount READ peerCount NOTIFY peersChanged)
    Q_PROPERTY(QString status READ status NOTIFY statusChanged)
    // Accept tracks sent by peers (never onto a deck that is playing).
    // "local": a controller drives only this instance. "all": it drives every
    // linked player; parameters of decks owned by peers are forwarded to them.
    // Controller only: this computer shares no decks and plays no audio; its
    // controller drives the decks of the other (audio) instance.
    // "independent": every computer plays its own audio and uses its own MIDI.
    // "main": audio and MIDI of the whole group run on this computer; the
    //         other computers automatically become remotes.
    // "remote": this computer plays no audio (library, display and controller only).
    Q_PROPERTY(QString linkMode READ linkMode WRITE setLinkMode NOTIFY linkModeChanged)
    // True while this computer plays no audio: mode "remote", or following a main device.
    Q_PROPERTY(bool controllerOnly READ controllerOnly NOTIFY controllerOnlyChanged)
    Q_PROPERTY(QString hubName READ hubName NOTIFY controllerOnlyChanged)
    // When on, switching between single and two-deck mode keeps the player in
    // its column (single B <-> B+D, single A <-> A+C).
    Q_PROPERTY(bool placementFollowsMode READ placementFollowsMode WRITE setPlacementFollowsMode NOTIFY placementFollowsModeChanged)
    // Pairing: every computer that should link needs the same code. Pair once;
    // the code is stored (in the shared config folder, so instances on one
    // computer pair automatically) and trusted from then on.
    Q_PROPERTY(QString pairingCode READ pairingCode NOTIFY groupChanged)
    Q_PROPERTY(QString groupFingerprint READ groupFingerprint NOTIFY groupChanged)
    // Frames from this network that were not signed with our group key.
    Q_PROPERTY(int rejectedPackets READ rejectedPackets NOTIFY rejectedChanged)
    // Mirror shared settings (cue behaviour, waveform look, ...) between linked
    // computers. Both sides must switch it on. Never touches audio, MIDI, paths or roles.
    // Fine tuning for tempo sync with a deck on another computer. Output
    // hardware delays differ between computers; positive = this computer
    // plays earlier relative to the master.
    Q_PROPERTY(double syncOffsetMs READ syncOffsetMs WRITE setSyncOffsetMs NOTIFY syncOffsetChanged)
    Q_PROPERTY(bool settingsSync READ settingsSync WRITE setSettingsSync NOTIFY settingsSyncChanged)
    Q_PROPERTY(QString controlScope READ controlScope WRITE setControlScope NOTIFY controlSettingsChanged)
    Q_PROPERTY(bool acceptRemoteControl READ acceptRemoteControl WRITE setAcceptRemoteControl NOTIFY controlSettingsChanged)
    // Non-empty while a peer vanished without saying goodbye.
    Q_PROPERTY(QString warning READ warning NOTIFY warningChanged)
    Q_PROPERTY(QString transferText READ transferText NOTIFY transferChanged)
    Q_PROPERTY(double transferProgress READ transferProgress NOTIFY transferChanged)
    Q_PROPERTY(bool acceptRemoteLoads READ acceptRemoteLoads WRITE setAcceptRemoteLoads NOTIFY acceptRemoteLoadsChanged)
    Q_PROPERTY(bool shareLibrary READ shareLibrary WRITE setShareLibrary NOTIFY shareLibraryChanged)

public:
    explicit BrockLinkManager(QObject* parent = nullptr);
    ~BrockLinkManager() override;

    // Samples a local deck. In single-player mode (deckCount 1) `index` is the
    // link slot, which is also the engine index; otherwise it is the local
    // deck position. Returns nullopt when that deck has nothing to share; nullopt when that deck has nothing to share.
    using StateProvider = std::function<std::optional<brocklink::DeckState>(int deckIndex)>;
    void setStateProvider(StateProvider provider) { m_provider = std::move(provider); }
    void shutdown();

    [[nodiscard]] bool enabled() const { return m_enabled; }
    void setEnabled(bool on);
    [[nodiscard]] QString manualRole() const;
    void setManualRole(const QString& role);
    [[nodiscard]] int slotBase() const { return m_slotBase; }
    void setSlotBase(int base);
    [[nodiscard]] int deckCount() const { return m_deckCount; }
    void setDeckCount(int count);

    [[nodiscard]] QString role() const;
    [[nodiscard]] QVariantList localSlots() const;
    [[nodiscard]] QVariantList remoteDecks() const;
    [[nodiscard]] QVariantList peers() const;
    [[nodiscard]] QVariantList playerTargets() const;
    // What the audio computer's deck of `slot` is doing (from its state messages).
    Q_INVOKABLE bool remoteDeckHasTrack(int slot) const;
    Q_INVOKABLE bool remoteDeckPlaying(int slot) const;
    // On-screen control of a computer without audio: runs `action` on player `slot` of the audio computer.
    Q_INVOKABLE bool sendDeckAction(int slot, const QString& action, double value = 0.0)
    {
        return forwardDeckAction(slot, action, value);
    }
    [[nodiscard]] int peerCount() const { return static_cast<int>(m_peers.size()); }
    [[nodiscard]] QString status() const { return m_status; }
    [[nodiscard]] QUuid instanceId() const { return m_instance; }
    [[nodiscard]] bool acceptRemoteLoads() const { return m_acceptLoads; }
    void setAcceptRemoteLoads(bool on);
    [[nodiscard]] bool shareLibrary() const { return m_shareLibrary; }
    void setShareLibrary(bool on);

    // Rows (title, artist, bpm, key, ..., path) of this instance's library, offered to peers.
    using CatalogProvider = std::function<QVariantList()>;
    void setCatalogProvider(CatalogProvider provider) { m_catalogProvider = std::move(provider); }
    // Asks a peer for its library list / for one of its files. Answers arrive as signals.
    Q_INVOKABLE void requestCatalog(const QString& instanceId, bool retry = false);
    Q_INVOKABLE void requestTrackFile(const QString& instanceId, const QString& path);
    // Sends `path` to the computer that plays the audio for player `slot` (for a computer without audio).
    Q_INVOKABLE bool sendLoadToSlot(int slot, const QString& path);
    // The analysis a peer holds for one of its catalog files (see AnalysisRequest).
    using AnalysisProvider = std::function<QVariantMap(const QString& path)>;
    void setAnalysisProvider(AnalysisProvider provider) { m_analysisProvider = std::move(provider); }
    // Analysis this computer forwards for a file it does not own (a track relayed from a third computer).
    void offerAnalysis(const QString& path, const QVariantMap& analysis);
    Q_INVOKABLE void requestTrackAnalysis(const QString& instanceId, const QString& path);
    // The file loaded on slot `slot` of a peer (a computer without audio shows that deck).
    using DeckPathProvider = std::function<QString(int engineIndex)>;
    void setDeckPathProvider(DeckPathProvider provider) { m_deckPathProvider = std::move(provider); }
    Q_INVOKABLE void requestDeckPath(const QString& instanceId, int slot);
    // Waveform overview of a deck of this computer (compressed, see buildWaveformOverview).
    using WaveformProvider = std::function<QByteArray(int engineIndex)>;
    void setWaveformProvider(WaveformProvider provider) { m_waveformProvider = std::move(provider); }
    // Asks the owner of a remote deck for its waveform (once per track; repeated calls are cheap).
    Q_INVOKABLE void wantWaveform(const QString& instanceId, int slot);

    void setKeyFile(const QString& path);
    [[nodiscard]] QString pairingCode() const { return m_group.displayCode(); }
    [[nodiscard]] QString groupFingerprint() const { return m_group.fingerprint(); }
    [[nodiscard]] int rejectedPackets() const { return m_rejected; }
    // Joins the group of another computer. Returns false for a malformed code.
    Q_INVOKABLE bool joinGroup(const QString& code);
    // Starts a new group (all other computers must join it again).
    Q_INVOKABLE void newGroup();
    [[nodiscard]] QString linkMode() const;
    void setLinkMode(const QString& mode);
    [[nodiscard]] bool placementFollowsMode() const { return m_placementFollowsMode; }
    void setPlacementFollowsMode(bool on)
    {
        if (on != m_placementFollowsMode) {
            m_placementFollowsMode = on;
            emit placementFollowsModeChanged();
        }
    }
    // The tempo master of the network when it is a deck on another computer.
    struct RemoteMaster {
        QUuid instance;
        int slot = 0;
        bool manual = false;
        qint64 claimMs = 0;
        bool hasTrack = false;
        bool playing = false;
        double trackBpm = 0.0;
        double effectiveBpm = 0.0;
        double positionSec = 0.0;
        double beatPhase = 0.0;      // 0..1 inside the beat
        double barPosition = 0.0;    // 0..1 inside the bar
        double beatLengthSec = 0.0;
        double keylockLatencySec = 0.0;
        quint64 trackGeneration = 0;
    };
    // The newest manual claim, else the oldest automatic one; none when no
    // peer deck is master or its state is stale. Extrapolated to now.
    [[nodiscard]] std::optional<RemoteMaster> remoteMaster() const;
    [[nodiscard]] double syncOffsetMs() const { return m_syncOffsetMs; }
    void setSyncOffsetMs(double ms)
    {
        ms = std::clamp(ms, -200.0, 200.0);
        if (ms != m_syncOffsetMs) {
            m_syncOffsetMs = ms;
            emit syncOffsetChanged();
        }
    }
    [[nodiscard]] bool settingsSync() const { return m_settingsSync; }
    void setSettingsSync(bool on);
    void publishSetting(const QString& key, const QString& value, qint64 stampMs);
    [[nodiscard]] bool controllerOnly() const { return m_playsNoAudio; }
    // Name of the main device this computer follows (empty when it does not follow one).
    [[nodiscard]] QString hubName() const;
    [[nodiscard]] QString controlScope() const { return m_controlAll ? QStringLiteral("all") : QStringLiteral("local"); }
    void setControlScope(const QString& scope);
    [[nodiscard]] bool acceptRemoteControl() const { return m_acceptControl; }
    void setAcceptRemoteControl(bool on);
    [[nodiscard]] QString warning() const;
    [[nodiscard]] QString transferText() const { return m_transferText; }
    [[nodiscard]] double transferProgress() const { return m_transferProgress; }
    Q_INVOKABLE void dismissWarning();

    // Thread-safe: may be called from a controller thread.
    // Decides where a controller parameter ("deckB_vol") goes. With scope "all"
    // it is addressed by player slot: decks owned by a peer are forwarded
    // (forwarded = true, drop it locally), local ones get this instance's own
    // deck letter. Anything else passes through unchanged.
    struct ControlRoute {
        bool forwarded = false;
        QString localParamId;
    };
    ControlRoute routeParameter(const QString& paramId, float value, int method, bool jog);
    // For on-screen controls of a computer without audio: sends the parameter to the
    // computer that plays it. Returns true when it was forwarded (do not act locally).
    Q_INVOKABLE bool forwardControl(const QString& paramId, double value, bool buttonLike);
    // A named action on the deck that plays player `slot` (togglePlay, cueButtonPress, ...).
    // Thread-safe like routeParameter(). False when this computer plays its own audio.
    bool forwardDeckAction(int slot, const QString& action, double value);

    // Asks the instance `instanceId` to load `path` on its player `slot`.
    // The path must be reachable by that instance (same machine or shared storage).
    Q_INVOKABLE void sendLoad(const QString& instanceId, int slot, const QString& path);
    // Same, but tells the peer a different path (tests, path remapping).
    void sendLoadAnnounced(const QString& instanceId, int slot, const QString& path, const QString& announced);

signals:
    void enabledChanged();
    void roleChanged();
    void slotsChanged();
    void slotBaseChanged();
    void peersChanged();
    void remoteDecksChanged();
    void statusChanged();
    void acceptRemoteLoadsChanged();
    void controlSettingsChanged();
    void groupChanged();
    void placementFollowsModeChanged();
    void settingsSyncChanged();
    void syncOffsetChanged();
    void remoteSetting(const QString& key, const QString& value, qint64 stampMs);
    void peerJoined();
    void rejectedChanged();
    void controllerOnlyChanged();
    void linkModeChanged();
    void warningChanged();
    void transferChanged();
    // A peer drives local deck parameter `paramId` (already in local deck letters).
    void remoteParameter(const QString& paramId, float value, int method, bool jog);
    // A computer without audio asked this one to run `action` on local deck `engineIndex`.
    void remoteDeckAction(int engineIndex, const QString& action, double value);
    // A peer asked to load `path` on local deck `engineIndex` (0..3).
    void loadRequested(int engineIndex, const QString& path, const QString& fromPeer);
    // Same, but the sender's analysis (beat grid, cues, loops, key, BPM) came with it: the deck plays
    // the file with it, read-only, instead of analysing it again and storing it.
    void loadWithAnalysisRequested(int engineIndex, const QString& path, const QVariantMap& analysis,
                                   const QString& fromInstance, const QString& remotePath, const QString& fromPeer);
    void remoteLoadResult(bool ok, const QString& peer, const QString& reason);
    void shareLibraryChanged();
    // The library of a peer that shares it (rows as listed by the peer).
    void peerCatalogReady(const QString& instanceId, const QString& peerName, const QVariantList& rows);
    void peerCatalogFailed(const QString& instanceId, const QString& reason);
    // The peer's library did not change since the copy this computer already holds.
    void peerCatalogUnchanged(const QString& instanceId);
    // A file of a peer's library arrived (or could not be fetched).
    void peerTrackFetched(const QString& instanceId, const QString& path, const QString& localPath);
    void peerTrackFailed(const QString& instanceId, const QString& path, const QString& reason);
    void peerAnalysisReady(const QString& instanceId, const QString& path, const QVariantMap& analysis);
    void peerAnalysisFailed(const QString& instanceId, const QString& path, const QString& reason);
    void peerDeckPath(const QString& instanceId, int slot, const QString& path);
    void peerDeckPathFailed(const QString& instanceId, int slot);

private:
    struct Peer {
        brocklink::Member member;
        QString name;
        QElapsedTimer lastSeen;
        QHostAddress address;
    };

    bool openSocket();
    void closeSocket();
    void sendDatagram(const QByteArray& payload);
    void applyGroup(const brocklink::GroupKey& group, bool store);
    void loadOrCreateGroup();
    void resetPeers();
    void readPending();
    void sendHello();
    void sendStates();
    void handleCommand(const brocklink::Command& command);
    void replyLoad(const brocklink::Command& request, bool ok, const QString& reason);
    void prunePeers();
    void recompute(bool keepSlots = false);
    void handleControl(const brocklink::Control& control);
    void removePeer(const QUuid& id, bool lost);
    void releaseHeld(const QUuid& sender);
    void finishRemoteLoad(bool ok, const QString& path, const QString& reason);
    void setTransfer(const QString& text, double fraction);
    [[nodiscard]] int localEngineForSlot(int slot) const;
    [[nodiscard]] static QString cacheDirectory();
    [[nodiscard]] QString localPlayerLabel() const;
    void setStatus(const QString& text);
    [[nodiscard]] brocklink::Member selfMember() const;
    [[nodiscard]] std::vector<brocklink::Member> peerMembers() const;

    StateProvider m_provider;
    bool m_enabled = false;
    bool m_acceptLoads = true;
    brocklink::ManualRole m_manualRole = brocklink::ManualRole::Auto;
    int m_slotBase = -1;
    bool m_placementFollowsMode = false;
    int m_deckCount = 2;

    QUuid m_instance = QUuid::createUuid();
    qint64 m_startMs = 0;
    QString m_name;
    QList<int> m_slots;
    QUuid m_master;
    QString m_status;

    QUdpSocket* m_socket = nullptr;
    QTimer m_stateTimer;
    QTimer m_helloTimer;
    QHash<QUuid, Peer> m_peers;
    QHash<QString, BrockLinkRemoteDeck*> m_remote; // key: "<instance>/<slot>"
    std::array<double, 4> m_lastSentPos{};
    std::array<qint64, 4> m_lastSentMs{};
    QElapsedTimer m_clock;
    brocklink::GroupKey m_group;
    QString m_keyFile;
    quint64 m_sendCounter = 0;
    QHash<QUuid, brocklink::ReplayWindow> m_windows;
    int m_rejected = 0;
    bool m_controlAll = false;
    bool m_settingsSync = false;
    double m_syncOffsetMs = 0.0;
    enum class Mode { Independent, Main, Remote };
    Mode m_mode = Mode::Independent;
    bool m_playsNoAudio = false;   // effective: plays no audio here
    QUuid m_hub;             // the elected main device (null if none)
    [[nodiscard]] int effectiveDeckCount() const { return m_playsNoAudio ? 0 : m_deckCount; }
    [[nodiscard]] bool wantsHub() const { return m_mode == Mode::Main; }
    bool m_acceptControl = true;
    QHash<QUuid, QString> m_lostPeers;             // vanished without goodbye
    QHash<QUuid, QSet<QString>> m_remoteHeld;      // buttons a peer holds down on this instance
    BrockLinkTransfer* m_transfer = nullptr;
    QString m_transferText;
    double m_transferProgress = 0.0;
    enum class DownloadKind { Load, Catalog, Fetch, Analysis, Waveform };
    struct PendingLoad {
        brocklink::Command request;
        int engineIndex = -1;
        QString peerName;
        DownloadKind kind = DownloadKind::Load;
        QString remotePath;   // Fetch: the path as the peer lists it
    };
    // Downloads wait for each other (one TCP download at a time). A library list never delays
    // a track a deck waits for: it is interrupted and asked for again afterwards.
    struct QueuedDownload {
        brocklink::Command offer;
        DownloadKind kind = DownloadKind::Fetch;
        QString peerName;
    };
    QList<QueuedDownload> m_downloadQueue;
    QList<brocklink::Command> m_loadQueue;   // tracks sent to this computer that wait their turn
    QSet<QUuid> m_catalogRetry;
    QSet<QUuid> m_catalogLoaded;   // peers whose library list this session already received
    void startNextDownload();
    QHash<QUuid, QList<QHostAddress>> m_peerAddresses;   // every sender address seen, newest first
    [[nodiscard]] QList<QHostAddress> downloadAddresses(const QUuid& peer) const;
    QHash<QUuid, int> m_catalogRetries;   // attempts left per peer
    void scheduleCatalogRetry(const QUuid& peer);
    bool m_shareLibrary = true;
    // A sent track waits for the sender's analysis before it goes to the deck.
    struct PendingPush {
        brocklink::Command request;
        int engineIndex = -1;
        QString localPath;
        QString peerName;
    };
    QHash<QString, PendingPush> m_pushLoads;       // "<sender>|<remote path>"
    QHash<QString, QVariantMap> m_pushAnalysis;    // path -> analysis of relayed files
    void deliverLoad(const brocklink::Command& request, int engineIndex, const QString& localPath,
                     const QString& peerName);
    void finishPush(const PendingPush& push, const QVariantMap& analysis);
    bool resolvePush(const QString& senderId, const QString& path, const QVariantMap& analysis);
    CatalogProvider m_catalogProvider;
    AnalysisProvider m_analysisProvider;
    DeckPathProvider m_deckPathProvider;
    WaveformProvider m_waveformProvider;
    QHash<QString, quint64> m_waveformRequested; // "<peer>|<slot>" -> track generation asked for
    QHash<QString, qint64> m_waveformAskedAt;
    QSet<QString> m_deckPathRequested; // "<peer>|<slot>"
    QSet<QString> m_analysisRequested; // "<peer>|<path>"
    QSet<QUuid> m_catalogRequested;   // peers whose catalog offer is expected
    QSet<QString> m_fetchRequested;   // "<peer>|<path>" of expected file offers
    QSet<QString> m_sharedPaths;   // paths of the catalog last offered: the only files served
    void replyOffer(const brocklink::Command& request, brocklink::CommandKind kind, bool ok,
                    const QString& text, const QString& offeredFile);
    void startPeerDownload(const brocklink::Command& offer, DownloadKind kind, const QString& peerName);
    void finishLibraryDownload(const PendingLoad& pending, bool ok, const QString& path, const QString& reason);
    // Library browsing commands; returns true when `command` was one of them.
    bool handleLibraryCommand(const brocklink::Command& command, const QString& peerName);
    std::optional<PendingLoad> m_pendingLoad;

    // Read by routeParameter() from any thread; written on the GUI thread.
    struct RouteTable {
        bool all = false;
        bool controllerOnly = false;
        int localEngine[brocklink::kMaxSlots] = {-1, -1, -1, -1};
        QUuid remoteOwner[brocklink::kMaxSlots];
        QUuid hub;   // where global parameters of a controller-only computer go
    };
    void updateRouteTable();
    void sendControl(const brocklink::Control& control);
    mutable QMutex m_routeMutex;
    RouteTable m_route;
    std::atomic<quint32> m_controlSeq{1u << 24}; // separate range from command seq
    quint32 m_commandSeq = 0;
    QHash<QUuid, QList<quint32>> m_seenCommands; // recent seq per sender, for de-duplication
};
