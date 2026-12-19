#include "app/AutomixController.h"

#include "app/MixerControl.h"
#include "app/SettingsManager.h"
#include "audio/AudioEngine.h"
#include "deck/DjEngine.h"
#include "domain/TrackData.h"
#include "library/LibraryDatabase.h"
#include "library/devices/DeviceLibraryManager.h"

#include <QDir>
#include <QFileInfo>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

using namespace brockdj::automix;

namespace {
constexpr auto kBarsKey = "automixTransitionBars";
constexpr double kTriggerGraceSec = 0.25;

bool atEnd(const DjEngine& deck)
{
    return deck.hasTrack() && !deck.isReverse() && !deck.audibleLoopActive()
        && deck.getDuration() > 0.0 && deck.getPosition() >= deck.getDuration() - 0.0001;
}
}

AutomixController::AutomixController(QObject* parent)
    : QObject(parent)
{
    m_timer.setInterval(50);
    connect(&m_timer, &QTimer::timeout, this, &AutomixController::tick);
}

AutomixController::~AutomixController()
{
    setEnabled(false);
}

void AutomixController::attach(DjEngine* deckA, DjEngine* deckB, MixerControl* mixer,
                               LibraryDatabase* library, SettingsManager* settings,
                               DeviceLibraryManager* devices)
{
    m_decks[0] = deckA;
    m_decks[1] = deckB;
    m_mixer = mixer;
    m_library = library;
    m_devices = devices;
    m_settingsManager = settings;

    for (int index = 0; index < 2; ++index) {
        DjEngine* const engine = m_decks[index];
        if (!engine)
            continue;
        connect(engine, &DjEngine::trackLoaded, this, [this, index]() { onDeckLoaded(index); });
        connect(engine, &DjEngine::trackLoadErrorChanged, this, [this, index]() { onDeckLoadError(index); });
    }
    if (library) {
        connect(library, &LibraryDatabase::queueChanged, this, [this]() {
            if (m_visibleMode)
                return;
            m_queueExhausted = false;
            if (!m_enabled)
                return;
            QMetaObject::invokeMethod(this, [this]() {
                if (m_enabled && m_state == State::Waiting && m_loadingDeck < 0)
                    startFromIdle(false);
                else
                    tick();
            }, Qt::QueuedConnection);
        });
    }
    if (settings) {
        bool ok = false;
        const int stored = settings->getUiState(QString::fromLatin1(kBarsKey)).toInt(&ok);
        if (ok)
            setTransitionBars(stored);
    }
}

DjEngine* AutomixController::deck(int index) const
{
    return index == 0 || index == 1 ? m_decks[index].data() : nullptr;
}

bool AutomixController::startVisibleList(const QVariantList& rows, int selectedRow)
{
    if (m_enabled || !deck(0) || !deck(1) || !m_mixer)
        return false;
    if (deck(0)->inputExternal() || deck(1)->inputExternal()
        || (deck(0)->isPlaying() && !atEnd(*deck(0)) && deck(1)->isPlaying() && !atEnd(*deck(1)))) {
        m_notice = tr("Auto Play benötigt zwei interne Decks, von denen höchstens eines läuft.");
        emit statusChanged();
        return false;
    }

    m_visibleTracks.clear();
    m_visibleTracks.reserve(rows.size());
    const DjEngine* playing = deck(0)->isPlaying() && !atEnd(*deck(0)) ? deck(0)
        : deck(1)->isPlaying() && !atEnd(*deck(1)) ? deck(1) : nullptr;
    const QString playingPath = playing ? playing->trackFilePath() : QString{};
    const QString playingId = playing ? playing->externalTrackIdentity() : QString{};
    qsizetype selected = -1;
    qsizetype current = -1;
    for (qsizetype i = 0; i < rows.size(); ++i) {
        const auto row = rows.at(i).toMap();
        const auto path = row.value(QStringLiteral("filePath")).toString();
        const auto id = row.value(QStringLiteral("trackId")).toString();
        const bool external = id.startsWith(QLatin1String("engine:")) || id.startsWith(QLatin1String("rekordbox:"))
            || id.startsWith(QLatin1String("local-rb:"));
        if (path.isEmpty() && !external)
            continue;
        if (selected < 0 && i >= selectedRow)
            selected = m_visibleTracks.size();
        if (playing && ((!playingId.isEmpty() && id == playingId)
                        || (!path.isEmpty() && QDir::cleanPath(path) == playingPath))
            && (current < 0 || i == selectedRow))
            current = m_visibleTracks.size();
        m_visibleTracks.append({path, external ? id : QString{}});
    }
    if (m_visibleTracks.isEmpty()) {
        m_notice = tr("Keine Titel in der aktuellen Ansicht.");
        emit statusChanged();
        return false;
    }
    m_nextRow = current >= 0 ? current + 1 : std::max<qsizetype>(0, selected);
    m_visibleMode = true;
    setEnabled(true);
    return m_enabled;
}

void AutomixController::setEnabled(bool enabled)
{
    if (m_enabled == enabled)
        return;
    m_enabled = enabled;
    if (!enabled) {
        m_timer.stop();
        if (m_state == State::Mixing) {
            if (auto* incoming = otherDeck(); incoming &&
                (!m_visibleMode || incoming->trackLoadGeneration() == m_loadGeneration)) {
                incoming->pause();
                if (m_visibleMode) {
                    incoming->setTempoPercent(m_previousIncomingTempo);
                    incoming->setSyncEnabled(m_previousIncomingSync);
                }
            }
            clearTransitionEq();
        }
        if (m_mixer)
            m_mixer->endAutomixCrossfader(mainDeck() && mainDeck()->isPlaying() && !atEnd(*mainDeck()) ? m_main : -1);
        ++m_loadSerial;
        m_loadingDeck = -1;
        m_resolvingExternal = false;
        m_visibleMode = false;
        m_visibleTracks.clear();
        m_mixNowRequested = false;
        m_next = NextState::None;
        setProgress(-1.0, 0.0);
        setState(State::Off);
        emit enabledChanged();
        return;
    }

    m_notice.clear();
    m_queueExhausted = false;
    DjEngine* const a = deck(0);
    DjEngine* const b = deck(1);
    const bool aPlaying = a && a->isPlaying() && !atEnd(*a);
    const bool bPlaying = b && b->isPlaying() && !atEnd(*b);
    m_main = aPlaying ? 0 : bPlaying ? 1 : 0;
    if (aPlaying && bPlaying)
        m_main = m_mixer && m_mixer->crossfaderState().value(QStringLiteral("position")).toDouble() > 0.0 ? 1 : 0;
    if (m_mixer)
        m_mixer->beginAutomixCrossfader(static_cast<float>(sideOf(m_main)));
    emit enabledChanged();
    if (aPlaying || bPlaying) {
        m_mainGeneration = mainDeck()->trackLoadGeneration();
        // A track the DJ already cued on the other deck is the obvious next one.
        DjEngine* const other = otherDeck();
        if (!m_visibleMode && other && other->hasTrack() && !other->isPlaying()) {
            m_next = NextState::Ready;
            m_nextTitle = other->trackTitle();
            m_nextArtist = other->trackArtist();
        } else {
            m_next = NextState::None;
        }
        setState(State::Playing);
    } else {
        startFromIdle(true);
    }
    m_timer.start();
    tick();
}

void AutomixController::setTransitionBars(int bars)
{
    bars = std::clamp(bars, 4, 64);
    if (bars == m_settings.transitionBars)
        return;
    m_settings.transitionBars = bars;
    if (m_settingsManager)
        m_settingsManager->setUiState(QString::fromLatin1(kBarsKey), QString::number(bars));
    emit transitionBarsChanged();
}

QString AutomixController::state() const
{
    switch (m_state) {
    case State::Off: return QStringLiteral("off");
    case State::Waiting: return QStringLiteral("waiting");
    case State::Starting: return QStringLiteral("starting");
    case State::Playing: return QStringLiteral("playing");
    case State::Mixing: return QStringLiteral("mixing");
    }
    return {};
}

QString AutomixController::statusText() const
{
    if (!m_notice.isEmpty())
        return m_notice;
    switch (m_state) {
    case State::Off: return tr("Automix aus");
    case State::Waiting: return tr("Warteschlange leer – Tracks hinzufügen");
    case State::Starting: return tr("Lade ersten Track …");
    case State::Mixing: return tr("Übergang läuft");
    case State::Playing:
        if (m_next == NextState::Loading)
            return tr("Lade nächsten Track …");
        if (m_next == NextState::Ready)
            return tr("Nächster Track bereit");
        return m_visibleMode ? tr("Kein weiterer Track in der aktuellen Liste")
                             : tr("Kein weiterer Track in der Warteschlange");
    }
    return {};
}

QString AutomixController::currentDeck() const
{
    if (m_state == State::Off || m_state == State::Waiting)
        return {};
    return m_main == 0 ? QStringLiteral("A") : QStringLiteral("B");
}

TrackTimeline AutomixController::timelineOf(const DjEngine& engine) const
{
    TrackTimeline timeline;
    timeline.durationSec = engine.getDuration();
    if (const TrackData* const data = engine.getTrackData()) {
        timeline.bpm = data->getBpm();
        if (const auto grid = data->getBeatGridSnapshot()) {
            timeline.downbeats.reserve(grid->size() / 4 + 1);
            for (const auto& marker : *grid) {
                if (marker.isDownbeat)
                    timeline.downbeats.push_back(marker.positionSec);
            }
        }
    }
    const QVariantList segments = engine.currentSegments();
    timeline.phrases.reserve(static_cast<std::size_t>(segments.size()));
    for (const QVariant& value : segments) {
        const QVariantMap segment = value.toMap();
        PhraseSpan span;
        span.startSec = segment.value(QStringLiteral("startTime")).toDouble();
        span.endSec = segment.value(QStringLiteral("endTime")).toDouble();
        span.kind = phraseKindFromLabel(segment.value(QStringLiteral("label")).toString().toLatin1().constData());
        timeline.phrases.push_back(span);
    }
    return timeline;
}

bool AutomixController::loadNextFromQueue(int deckIndex)
{
    if (m_visibleMode)
        return loadListedTrack(deckIndex);
    DjEngine* const target = deck(deckIndex);
    if (!target || !m_library)
        return false;
    const QVariantList queue = m_library->getQueueTracks();
    for (const QVariant& value : queue) {
        const QVariantMap track = value.toMap();
        const QString trackId = track.value(QStringLiteral("trackId")).toString();
        const QString path = track.value(QStringLiteral("filePath")).toString();
        m_library->dequeueTrack(trackId);
        if (path.isEmpty() || !QFileInfo::exists(path))
            continue;
        m_loadingDeck = deckIndex;
        m_loadingPath = path;
        m_nextTitle = track.value(QStringLiteral("title")).toString();
        m_nextArtist = track.value(QStringLiteral("artist")).toString();
        target->loadTrack(path);
        emit statusChanged();
        return true;
    }
    return false;
}

bool AutomixController::loadListedTrack(int deckIndex)
{
    if (m_nextRow >= m_visibleTracks.size())
        return false;
    const auto entry = m_visibleTracks.at(m_nextRow++);
    m_loadingDeck = deckIndex;
    m_loadGeneration = deck(deckIndex)->trackLoadGeneration();
    m_next = NextState::Loading;
    m_nextTitle = QFileInfo(entry.path).fileName();
    m_nextArtist.clear();
    if (m_state == State::Waiting || m_state == State::Off)
        setState(State::Starting);
    emit statusChanged();
    if (entry.externalId.isEmpty()) {
        startListedTrack(entry.path);
    } else if (m_devices) {
        m_resolvingExternal = true;
        const auto serial = ++m_loadSerial;
        m_devices->requestDeckLoad(entry.externalId, deckIndex == 0 ? QStringLiteral("A") : QStringLiteral("B"),
            [self = QPointer<AutomixController>(this), serial](const QVariantMap& request, const QString& error) {
                if (!self || serial != self->m_loadSerial)
                    return;
                auto* target = self->deck(self->m_loadingDeck);
                if (!target || (error.isEmpty() && request.isEmpty())
                    || self->m_loadGeneration != target->trackLoadGeneration()
                    || (target->isPlaying() && !atEnd(*target))) {
                    self->setEnabled(false);
                    return;
                }
                self->m_resolvingExternal = false;
                if (!error.isEmpty()) {
                    self->onDeckLoadError(self->m_loadingDeck, error);
                    return;
                }
                self->startListedTrack(request.value(QStringLiteral("filePath")).toString(), request);
            });
    } else {
        onDeckLoadError(deckIndex, tr("Externe Bibliothek nicht verfügbar."));
    }
    return true;
}

void AutomixController::startListedTrack(const QString& path, const QVariantMap& external)
{
    auto* target = deck(m_loadingDeck);
    m_loadingPath = QFileInfo(path).canonicalFilePath();
    if (m_loadingPath.isEmpty()) {
        onDeckLoadError(m_loadingDeck, tr("Audiodatei nicht gefunden: %1").arg(path));
        return;
    }
    m_loadGeneration = target->trackLoadGeneration() + 1;
    if (external.isEmpty())
        target->loadTrack(path);
    else
        target->loadExternalTrack(external);
}

void AutomixController::startFromIdle(bool allowResume)
{
    if (!m_visibleMode)
        m_main = 0;
    DjEngine* const a = mainDeck();
    if (!a)
        return;
    if (m_visibleMode && a->isPlaying() && atEnd(*a))
        a->pause();
    if (loadNextFromQueue(m_main)) {
        setState(State::Starting);
        return;
    }
    if (m_visibleMode) {
        setEnabled(false);
        return;
    }
    // Nothing queued: play what is already on deck A, if anything is left of it.
    if (allowResume && a->hasTrack() && a->getPosition() < a->getDuration() - 10.0) {
        playStartedDeck();
        return;
    }
    m_queueExhausted = true;
    m_nextTitle.clear();
    m_nextArtist.clear();
    setState(State::Waiting);
}

void AutomixController::playStartedDeck()
{
    DjEngine* const engine = mainDeck();
    if (!engine)
        return;
    const double duration = engine->getDuration();
    if (m_state == State::Starting && duration > 0.0) {
        if (m_visibleMode) {
            engine->setSyncEnabled(false);
            engine->setTempoPercent(0.0);
        }
        engine->setPosition(static_cast<float>(introStartSec(timelineOf(*engine)) / duration));
    }
    if (m_mixer)
        m_mixer->setAutomixCrossfader(static_cast<float>(sideOf(m_main)));
    m_mainGeneration = engine->trackLoadGeneration();
    engine->play();
    m_next = NextState::None;
    m_nextTitle.clear();
    m_nextArtist.clear();
    setState(State::Playing);
}

void AutomixController::onDeckLoaded(int deckIndex)
{
    if (!m_enabled)
        return;
    if (m_visibleMode) {
        if (deckIndex == m_loadingDeck && (m_resolvingExternal
            || m_loadGeneration != deck(deckIndex)->trackLoadGeneration()
            || m_loadingPath != deck(deckIndex)->trackFilePath())) {
            setEnabled(false);
            return;
        }
        if (deckIndex != m_loadingDeck)
            return;
    }
    if (deckIndex != m_loadingDeck) {
        // The DJ loaded something on the waiting deck: respect that choice.
        if (m_state == State::Playing && deckIndex == 1 - m_main && m_loadingDeck < 0) {
            DjEngine* const engine = deck(deckIndex);
            m_next = NextState::Ready;
            m_nextTitle = engine ? engine->trackTitle() : QString();
            m_nextArtist = engine ? engine->trackArtist() : QString();
            emit statusChanged();
        }
        return;
    }
    m_loadingDeck = -1;
    m_loadingPath.clear();
    m_notice.clear();
    m_nextTitle = deck(deckIndex)->trackTitle();
    m_nextArtist = deck(deckIndex)->trackArtist();
    if (m_state == State::Starting && deckIndex == m_main) {
        playStartedDeck();
        return;
    }
    m_next = NextState::Ready;
    emit statusChanged();
}

void AutomixController::onDeckLoadError(int deckIndex)
{
    DjEngine* const engine = deck(deckIndex);
    if (engine && !engine->trackLoadError().isEmpty())
        onDeckLoadError(deckIndex, engine->trackLoadError());
}

void AutomixController::onDeckLoadError(int deckIndex, const QString& error)
{
    if (!m_enabled || deckIndex != m_loadingDeck)
        return;
    m_loadingDeck = -1;
    m_loadingPath.clear();
    if (m_visibleMode) {
        m_next = NextState::None;
        m_notice = tr("Auto Play überspringt einen Titel: %1").arg(error);
        emit statusChanged();
        return;
    }
    if (m_state == State::Starting) {
        startFromIdle(false);
        return;
    }
    m_next = NextState::None;
    emit statusChanged();
}

void AutomixController::tick()
{
    if (!m_enabled)
        return;
    if (m_visibleMode) {
        DjEngine* const main = mainDeck();
        DjEngine* const other = otherDeck();
        if (!main || !other || main->inputExternal() || other->inputExternal()
            || (m_state != State::Starting && main->trackLoadGeneration() != m_mainGeneration)
            || (m_loadingDeck >= 0 && deck(m_loadingDeck)->trackLoadGeneration() != m_loadGeneration)
            || (m_next == NextState::Ready && other->trackLoadGeneration() != m_loadGeneration)) {
            setEnabled(false);
            return;
        }
        if (m_state == State::Starting && m_loadingDeck < 0) {
            startFromIdle(false);
            return;
        }
        if (m_state == State::Playing) {
            if (other->isPlaying()) {
                if (!atEnd(*other)) {
                    setEnabled(false);
                    return;
                }
                other->pause();
            }
            if (atEnd(*main)) {
                if (m_next == NextState::Ready) {
                    main->pause();
                    m_main = 1 - m_main;
                    setState(State::Starting);
                    playStartedDeck();
                } else if (m_queueExhausted) {
                    main->pause();
                    if (m_notice.isEmpty())
                        m_notice = tr("Ende der aktuellen Liste.");
                    setEnabled(false);
                } else if (m_loadingDeck < 0) {
                    m_queueExhausted = !loadNextFromQueue(1 - m_main);
                }
                return;
            }
        }
    }
    if (m_state == State::Mixing) {
        updateTransition();
        return;
    }
    if (m_state == State::Starting)
        return;

    DjEngine* main = mainDeck();
    if (!main || !main->isPlaying()) {
        DjEngine* const other = otherDeck();
        if (other && other->isPlaying()) {
            m_main = 1 - m_main;
            m_next = NextState::None;
            main = other;
        } else {
            setProgress(-1.0, 0.0);
            // Paused by the DJ in the middle of a track: wait until it plays again.
            if (main && main->hasTrack() && m_state == State::Playing
                && main->getPosition() < main->getDuration() - 1.0)
                return;
            if (other && m_next == NextState::Ready && m_state == State::Playing) {
                // The track ran out before a transition could start: hard cut
                // to the prepared one rather than leaving silence.
                m_main = 1 - m_main;
                m_state = State::Starting;
                playStartedDeck();
            } else if (m_loadingDeck < 0 && m_state != State::Waiting) {
                startFromIdle(false);
            }
            return;
        }
    }
    setState(State::Playing);

    DjEngine* const other = otherDeck();
    if (!other)
        return;
    if (m_next == NextState::None && m_loadingDeck < 0 && !m_queueExhausted && !other->isPlaying()) {
        if (loadNextFromQueue(1 - m_main)) {
            if (!m_visibleMode)
                m_next = NextState::Loading;
        } else {
            m_queueExhausted = true;
            m_nextTitle.clear();
            m_nextArtist.clear();
        }
        emit statusChanged();
    }
    if (m_next != NextState::Ready || other->isPlaying()) {
        setProgress(-1.0, 0.0);
        setPlanText({});
        return;
    }
    if (main->isReverse() || main->audibleLoopActive()) {
        setProgress(-1.0, 0.0);
        setPlanText({});
        return;
    }

    const double position = main->getPosition();
    const auto outgoing = timelineOf(*main);
    const auto incoming = timelineOf(*other);
    const double earliest = position - kTriggerGraceSec;
    const TransitionPlan plan = m_visibleMode
        ? planQuickTransition(outgoing, incoming, earliest, m_mixNowRequested)
        : planTransition(outgoing, incoming, m_settings, earliest, m_mixNowRequested);
    if (!plan.valid) {
        setProgress(-1.0, 0.0);
        return;
    }
    QString anchor;
    switch (plan.anchor) {
    case TransitionAnchor::Outro: anchor = tr("Outro"); break;
    case TransitionAnchor::Phrase: anchor = tr("Phrase"); break;
    case TransitionAnchor::Bar: anchor = tr("Takt"); break;
    case TransitionAnchor::Immediate: anchor = tr("Sofort"); break;
    case TransitionAnchor::Time: anchor = tr("Ohne Beatgrid"); break;
    }
    if (m_visibleMode && plan.beatAligned)
        setPlanText(tr("%1 · %2 Beats").arg(anchor).arg(plan.bars * m_settings.beatsPerBar));
    else
        setPlanText(plan.beatAligned && plan.bars > 0
            ? tr("%1 · %2 Takte").arg(anchor).arg(plan.bars)
            : tr("%1 · %2 s").arg(anchor).arg(std::lround(plan.outLengthSec)));

    if (position >= plan.outStartSec) {
        beginTransition(plan, position);
        return;
    }
    const double trackBpm = main->getTrackData() ? main->getTrackData()->getBpm() : 0.0;
    const double rate = trackBpm > 0.0 && main->getCurrentBpm() > 0.0
        ? main->getCurrentBpm() / trackBpm : 1.0;
    setProgress((plan.outStartSec - position) / std::max(0.05, rate), 0.0);
}

void AutomixController::beginTransition(const TransitionPlan& plan, double outPosition)
{
    DjEngine* const main = mainDeck();
    DjEngine* const incoming = otherDeck();
    if (!main || !incoming)
        return;
    m_plan = plan;
    m_mixNowRequested = false;
    const int in = 1 - m_main;

    if (m_mixer) {
        m_mixer->setAutomixCrossfader(static_cast<float>(sideOf(m_main)));
        AudioEngine::setAutomixBassCuts(in == 0 ? 1.0f : 0.0f, in == 1 ? 1.0f : 0.0f);
    }

    if (m_visibleMode) {
        m_previousIncomingTempo = incoming->getTempoPercent();
        m_previousIncomingSync = incoming->syncEnabled();
        const auto* data = incoming->getTrackData();
        m_matchedTempoPercent = quickMatchTempoPercent(
            main->getCurrentBpm(), data ? data->bpmAt(plan.inStartSec) : 0.0);
        // The global sync follower would keep fighting the return to native BPM.
        incoming->setSyncEnabled(false);
        incoming->setTempoPercent(m_matchedTempoPercent);
        if (plan.beatAligned)
            m_plan.inPerOut = incoming->getTempoRatio() / std::max(0.01, main->getTempoRatio());
    } else if (plan.beatAligned) {
        // The outgoing deck must lead: it is the one the audience hears.
        incoming->setSyncEnabled(false);
        main->setSyncEnabled(true);
    }
    const double duration = incoming->getDuration();
    if (duration > 0.0) {
        const double target = m_visibleMode && !plan.beatAligned
            ? plan.inStartSec : incomingPositionFor(m_plan, outPosition);
        incoming->setPosition(static_cast<float>(std::clamp(target, 0.0, duration) / duration));
    }
    if (!m_visibleMode && plan.beatAligned)
        incoming->setSyncEnabled(true);
    incoming->play();
    if (!m_visibleMode && plan.beatAligned)
        incoming->reSync();

    setState(State::Mixing);
    setProgress(0.0, 0.0);
}

void AutomixController::updateTransition()
{
    DjEngine* const main = mainDeck();
    DjEngine* const incoming = otherDeck();
    if (!incoming || !incoming->isPlaying()) {
        // The DJ stopped the incoming track: hand control back.
        abortTransition();
        return;
    }
    const double progress = main && m_plan.outLengthSec > 0.0
        ? (main->getPosition() - m_plan.outStartSec) / m_plan.outLengthSec
        : 1.0;
    if (!main || !main->isPlaying() || atEnd(*main) || progress >= 1.0) {
        finishTransition();
        return;
    }
    const TransitionLevels levels = transitionLevelsAt(m_plan, progress);
    if (m_visibleMode)
        incoming->setTempoPercent(quickReturnTempoPercent(m_plan, m_matchedTempoPercent, progress));
    const int in = 1 - m_main;
    if (m_mixer) {
        const double from = sideOf(m_main);
        m_mixer->setAutomixCrossfader(static_cast<float>(from + (sideOf(in) - from) * levels.incoming));
        const auto outgoingCut = static_cast<float>(levels.outLowKill);
        const auto incomingCut = static_cast<float>(levels.inLowKill);
        AudioEngine::setAutomixBassCuts(m_main == 0 ? outgoingCut : incomingCut,
                                        m_main == 1 ? outgoingCut : incomingCut);
    }
    setProgress(0.0, std::clamp(progress, 0.0, 1.0));
}

void AutomixController::clearTransitionEq()
{
    AudioEngine::setAutomixBassCuts(0.0f, 0.0f);
}

void AutomixController::finishTransition()
{
    DjEngine* const main = mainDeck();
    const int in = 1 - m_main;
    if (m_mixer)
        m_mixer->setAutomixCrossfader(static_cast<float>(sideOf(in)));
    if (main) {
        if (main->isPlaying())
            main->pause();
        if (!m_visibleMode && m_plan.beatAligned)
            main->setSyncEnabled(false);   // the new track takes over as sync leader
    }
    if (m_visibleMode)
        otherDeck()->setTempoPercent(0.0);
    clearTransitionEq();
    m_main = in;
    m_mainGeneration = mainDeck()->trackLoadGeneration();
    m_next = NextState::None;
    m_nextTitle.clear();
    m_nextArtist.clear();
    setPlanText({});
    setProgress(-1.0, 0.0);
    setState(State::Playing);
}

void AutomixController::abortTransition()
{
    if (m_mixer)
        m_mixer->setAutomixCrossfader(static_cast<float>(sideOf(m_main)));
    setEnabled(false);
}

void AutomixController::mixNow()
{
    if (!m_enabled || m_state != State::Playing || m_next != NextState::Ready)
        return;
    m_mixNowRequested = true;
    tick();
}

void AutomixController::skipNext()
{
    if (!m_enabled || m_state == State::Mixing || m_state == State::Starting)
        return;
    ++m_loadSerial;
    m_loadingDeck = -1;
    m_resolvingExternal = false;
    m_loadingPath.clear();
    m_next = NextState::None;
    m_mixNowRequested = false;
    m_queueExhausted = false;
    m_nextTitle.clear();
    m_nextArtist.clear();
    emit statusChanged();
    tick();
}

void AutomixController::setState(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    emit statusChanged();
}

void AutomixController::setProgress(double secondsToMix, double mixProgress)
{
    if (std::abs(secondsToMix - m_secondsToMix) < 0.05 && std::abs(mixProgress - m_mixProgress) < 0.002)
        return;
    m_secondsToMix = secondsToMix;
    m_mixProgress = mixProgress;
    emit progressChanged();
}

void AutomixController::setPlanText(const QString& text)
{
    if (m_planText == text)
        return;
    m_planText = text;
    emit statusChanged();
}
