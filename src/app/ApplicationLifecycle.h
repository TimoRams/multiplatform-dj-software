#pragma once

#include "app/ControlClock.h"
#include "audio/AudioEngine.h"

#include <QPointer>
#include <QQuickWindow>
#include <QQmlApplicationEngine>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>

class DjEngine;
class ParameterStore;
class MidiControllerManager;
class ControllerIntegrationManager;
class LibraryManager;
class LibraryDatabase;
class LibraryTableModel;
class LibraryAnalysisManager;
class DeviceLibraryManager;
class FxManager;
class LinkManager;
class BrockLinkManager;
class DualScreenController;
class SongRequestController;
class TerminalUi;
class SystemMonitor;
class CursorControl;
class CoverArtProvider;
class LibraryCoverService;
class LibraryPreviewPlayer;
class SamplerController;
class RmxController;
class AutomixController;
class MidiClockController;
class StemsController;
class MixTracklistController;
class SettingsManager;
class AppConfig;
class MixerControl;
class AudioDeviceService;
class AudioPageCache;
class MediaIoScheduler;
class UiScaleController;
class WaveformZoomController;
class RenderPressurePolicy;
namespace engine::sync { class SyncCoordinator; }

enum class QmlContextProperty : std::uint8_t {
    SettingsManager,
    AppConfig,
    AppExit,
    DeckA,
    DeckB,
    DeckC,
    DeckD,
    LibraryManager,
    LibraryDatabase,
    LibraryModel,
    LibraryAnalyzer,
    DeviceLibraryManager,
    FxManager,
    LinkManager,
    SystemMonitor,
    ParameterStore,
    MidiManager,
    ControllerManager,
    CursorControl,
    UiScaleController,
    WaveformZoomController,
    RenderPressurePolicy,
    MixerControl,
    ControlClock,
    LibraryCover,
    LibraryPreview,
    SetRecorder,
    Sampler,
    Rmx,
    Automix,
    MidiClock,
    MixTracklist,
    Stems,
    BrockLink,
    DualScreen,
    SongRequests,
    Count
};

struct QmlContextPropertyContract {
    const char* name;
    bool clearAsInvalidVariant = false;
};

inline constexpr std::array<QmlContextPropertyContract,
                            static_cast<std::size_t>(QmlContextProperty::Count)>
    kQmlContextPropertyContract {{
        {"settingsManager"},
        {"appConfig", true},
        {"appExit"},
        {"deckA"},
        {"deckB"},
        {"deckC"},
        {"deckD"},
        {"libraryManager"},
        {"libraryDb"},
        {"libraryModel"},
        {"libraryAnalyzer"},
        {"deviceLibraryManager"},
        {"fxManager"},
        {"linkManager"},
        {"sysMonitor"},
        {"parameterStore"},
        {"midiManager"},
        {"controllerManager"},
        {"cursorControl"},
        {"uiScaleController"},
        {"waveformZoomController"},
        {"renderPressurePolicy"},
        {"mixerControl"},
        {"controlClock"},
        {"libraryCover"},
        {"libraryPreview"},
        {"setRecorder"},
        {"sampler"},
        {"rmx"},
        {"automix"},
        {"midiClock"},
        {"mixTracklist"},
        {"stems"},
        {"brockLink"},
        {"dualScreenController"},
        {"songRequests"}
    }};

// QML entry point for ordered app teardown before Qt.quit().
class AppExitGate final : public QObject
{
    Q_OBJECT

public:
    explicit AppExitGate(QObject* parent = nullptr) : QObject(parent) {}

    void setHandler(std::function<void(bool manualBackup)> handler)
    {
        m_handler = std::move(handler);
    }

    Q_INVOKABLE void finalizeExit(bool manualBackup)
    {
        if (m_handler)
            m_handler(manualBackup);
    }

private:
    std::function<void(bool manualBackup)> m_handler;
};

struct ApplicationRuntime {
    QQmlApplicationEngine* engine = nullptr;
    SettingsManager* settingsManager = nullptr;
    AppConfig* appConfig = nullptr;
    AppExitGate* exitGate = nullptr;

    std::unique_ptr<AudioDeviceService> audioDeviceService;
    std::unique_ptr<AudioPageCache> audioPageCache;
    std::unique_ptr<AudioEngine> audioEngine;
    std::unique_ptr<ControlClock> controlClock;
    ControlClock::Registration syncClockRegistration;
    std::unique_ptr<engine::sync::SyncCoordinator> syncCoordinator;
    std::unique_ptr<DjEngine> deckA;
    std::unique_ptr<DjEngine> deckB;
    std::unique_ptr<DjEngine> deckC;
    std::unique_ptr<DjEngine> deckD;

    std::unique_ptr<ParameterStore> parameterStore;
    std::unique_ptr<MediaIoScheduler> mediaIoScheduler;
    std::unique_ptr<MixerControl> mixerControl;
    QPointer<MidiControllerManager> midiManager;
    std::unique_ptr<ControllerIntegrationManager> controllerManager;

    std::unique_ptr<LibraryManager> libraryManager;
    std::unique_ptr<LibraryDatabase> libraryDb;
    std::unique_ptr<LibraryTableModel> libraryTableModel;
    std::unique_ptr<LibraryAnalysisManager> libraryAnalysisManager;
    std::unique_ptr<DeviceLibraryManager> deviceLibraryManager;
    std::unique_ptr<LibraryPreviewPlayer> libraryPreviewPlayer;
    AudioEngine::AuxRegistration previewRegistration;
    std::unique_ptr<SamplerController> sampler;
    std::unique_ptr<RmxController> rmx;
    std::unique_ptr<AutomixController> automix;
    std::unique_ptr<MidiClockController> midiClock;
    std::unique_ptr<StemsController> stems;
    std::unique_ptr<MixTracklistController> mixTracklist;

    std::unique_ptr<FxManager> fxManager;
    std::unique_ptr<LinkManager> linkManager;
    std::unique_ptr<BrockLinkManager> brockLink;
    std::unique_ptr<DualScreenController> dualScreen;
    std::unique_ptr<SongRequestController> songRequests;
    std::unique_ptr<TerminalUi> terminalUi;
    std::unique_ptr<SystemMonitor> sysMonitor;
    std::unique_ptr<CursorControl> cursorControl;
    std::unique_ptr<UiScaleController> uiScaleController;
    std::unique_ptr<WaveformZoomController> waveformZoomController;
    std::unique_ptr<RenderPressurePolicy> renderPressurePolicy;
    std::unique_ptr<CoverArtProvider> coverProvider;
    std::unique_ptr<LibraryCoverService> libraryCoverService;

    CoverArtProvider* coverProviderPtr = nullptr;
    QPointer<QObject> rootObjectForStartup;
    bool runtimeInitStarted = false;
    bool stopping = false;
    bool exitTeardownStarted = false;
    bool exitTeardownComplete = false;
    bool shutdownStarted = false;
};

namespace ApplicationLifecycle {

void stopQuickWindowRendering(QQuickWindow* window);

void setQmlContextProperty(QQmlApplicationEngine& engine,
                           QmlContextProperty property,
                           QObject* object);

void clearQmlContextProperties(QQmlApplicationEngine& engine);

// Phase 1: user-initiated exit (AppExitGate) — decks, GPU, library, controllers, MIDI.
void performExitTeardown(ApplicationRuntime& runtime, bool manualBackup);

// Phase 2: post event-loop — audio device, transport readers, QML teardown, settings.
void shutdownApplication(ApplicationRuntime& runtime);

} // namespace ApplicationLifecycle
