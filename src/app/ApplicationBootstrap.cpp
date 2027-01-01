#include "ApplicationBootstrap.h"
#include "ApplicationLifecycle.h"
#include "DualScreenController.h"
#include "TerminalUi.h"
#include "audio/SamplerController.h"
#include "RmxController.h"
#include "app/AutomixController.h"
#include "app/MidiClockController.h"
#include "stems/StemsController.h"
#include "app/MixTracklistController.h"
#include "platform/PosixSignalHandler.h"
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <memory>

// Qt Includes
#include <QByteArray>
#include <QGuiApplication>
#include <QJSValue>
#include <QLoggingCategory>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QQmlContext>
#include <QQmlEngine>
#include <QtQml/qqml.h>
#include <QFont>
#include <QIcon>
#include <QMimeData>
#include <QMouseEvent>
#include <QQuickItem>
#include <QSize>
#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QRegularExpression>
#include <QTemporaryDir>
#include "audio/DrumKit.h"
#include "requests/SongRequestController.h"
#include "app/DragEnterPosition.h"
#include <QDropEvent>
#include <QEvent>
#include <QEventLoop>
#include <QTimer>
#include <QStandardPaths>
#include <QThread>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QPointer>
#include <QQuickGraphicsConfiguration>
#include <QScreen>
#include <QSGRendererInterface>
#include <QTemporaryDir>
#include <QtGlobal>

#include "deck/DjEngine.h"
#include "domain/TrackData.h"
#include "audio/AudioEngine.h"
#include "audio/RenderModeRouter.h"
#include "audio/TimeStretchProcessor.h"
#include "library/LibraryManager.h"
#include "library/devices/DeviceLibraryManager.h"
#include "library/usb/PlayerUsbExport.h"
#include "library/MediaIoScheduler.h"
#include "library/LibraryCoverService.h"
#include "library/LibraryPreviewPlayer.h"
#include "waveform/WaveformCache.h"
#include <QQuickImageProvider>
#include "fx/FxManager.h"
#include "link/LinkManager.h"
#include "link/brock/BrockLinkManager.h"
#include "link/brock/BrockLinkMirror.h"
#include "link/brock/BrockLinkEngineState.h"
#include "platform/SystemMonitor.h"
#include "controllers/midi/ParameterStore.h"
#include "MixerControl.h"
#include "controllers/midi/MidiControllerManager.h"
#include "controllers/ControllerIntegrationManager.h"
#include "SettingsManager.h"
#include "library/LibraryDatabase.h"
#include "library/LibraryTableModel.h"
#include "library/LibraryAnalysisManager.h"
#include "app/CursorControl.h"
#include "audio/device/AudioDeviceService.h"
#include "audio/cache/AudioPageCache.h"
#include "deck/sync/DeckSync.h"
#include "app/ControlClock.h"
#include "app/UiPreferences.h"
#include "app/RenderPressurePolicy.h"

using namespace Qt::StringLiterals;

namespace {
std::uint64_t audioCacheBudgetBytesFromEnv()
{
    constexpr std::uint64_t kMinMb = 64;
    constexpr std::uint64_t kMaxMb = 2048;
    const auto installedMemoryMb = static_cast<std::uint64_t>(
        std::max(0, juce::SystemStats::getMemorySizeInMegabytes()));
    // A larger read-ahead cache prevents disk I/O bursts from competing with
    // audio on modern systems, but keeps the former 256 MiB default on
    // memory-constrained machines.
    const std::uint64_t defaultMb = installedMemoryMb >= 16ull * 1024ull
        ? 512 : 256;

    bool ok = false;
    const int configuredMb = qEnvironmentVariableIntValue("BROCKDJ_AUDIO_CACHE_MB", &ok);
    if (!ok || configuredMb <= 0)
        return defaultMb * 1024ull * 1024ull;

    const auto boundedMb = std::clamp<std::uint64_t>(
        static_cast<std::uint64_t>(configuredMb), kMinMb, kMaxMb);
    return boundedMb * 1024ull * 1024ull;
}

int audioRealtimePriorityFromEnv()
{
    bool ok = false;
    const int configured = qEnvironmentVariableIntValue("BROCKDJ_AUDIO_RT_PRIORITY", &ok);
    return platform::AudioThreadScheduling::normalizeRealtimePriority(
        ok ? configured : platform::AudioThreadScheduling::kDefaultRealtimePriority);
}

TimeStretchBackend timeStretchBackendForSetting(const QString& backend)
{
    return backend.compare(QLatin1String("rubberband"), Qt::CaseInsensitive) == 0
        ? TimeStretchBackend::RubberBand : TimeStretchBackend::Signalsmith;
}

QtMessageHandler g_previousMessageHandler = nullptr;
const QString kBreezeDialOverrideWarning = QStringLiteral("Member fillColor of the object BreezeDial overrides a member of the base object");

bool renderDiagnosticsEnabled()
{
    const auto value = qEnvironmentVariable("BROCKDJ_RENDER_DIAGNOSTICS")
                           .trimmed().toLower();
    return value == "1" || value == "true" || value == "on";
}

const char* graphicsApiName(QSGRendererInterface::GraphicsApi api)
{
    switch (api) {
    case QSGRendererInterface::Software: return "software";
    case QSGRendererInterface::OpenVG: return "openvg";
    case QSGRendererInterface::OpenGL: return "opengl";
    case QSGRendererInterface::Direct3D11: return "d3d11";
    case QSGRendererInterface::Vulkan: return "vulkan";
    case QSGRendererInterface::Metal: return "metal";
    case QSGRendererInterface::Null: return "null";
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
    case QSGRendererInterface::Direct3D12: return "d3d12";
#endif
    case QSGRendererInterface::Unknown: break;
    }
    return "unknown";
}

class RenderDiagnosticsEventFilter final : public QObject
{
public:
    explicit RenderDiagnosticsEventFilter(QObject* parent)
        : QObject(parent)
    {
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        auto* window = qobject_cast<QWindow*>(watched);
        if (!window)
            return QObject::eventFilter(watched, event);
        switch (event->type()) {
        case QEvent::Expose:
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::WindowStateChange:
        case QEvent::ScreenChangeInternal:
#if QT_VERSION >= QT_VERSION_CHECK(6, 6, 0)
        case QEvent::DevicePixelRatioChange:
#endif
            qInfo() << "[render-diagnostics] window event=" << event->type()
                    << "visible=" << window->isVisible()
                    << "exposed=" << window->isExposed()
                    << "state=" << window->windowState()
                    << "size=" << window->size()
                    << "dpr=" << window->devicePixelRatio()
                    << "screen="
                    << (window->screen() ? window->screen()->name() : QString());
            break;
        default:
            break;
        }
        return QObject::eventFilter(watched, event);
    }
};

void configureQtRuntimeDefaults()
{
    // Cross-platform UI: never inherit the host OS Quick Controls theme (e.g. KDE Breeze).
    qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    if (qEnvironmentVariableIsEmpty("QT_LOGGING_RULES")) {
        qputenv("QT_LOGGING_RULES", renderDiagnosticsEnabled()
                ? "qt.scenegraph.general=true;qt.rhi.general=true"
                : "qt.scenegraph.general=false;qt.rhi.general=false");
    }
}

void filteredMessageHandler(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    if (message.contains(kBreezeDialOverrideWarning))
        return;

    if (g_previousMessageHandler)
        g_previousMessageHandler(type, context, message);
    else {
        const QByteArray formatted = qFormatLogMessage(type, context, message).toLocal8Bit();
        std::fprintf(stderr, "%s\n", formatted.constData());
    }
}

#if defined(Q_OS_LINUX)
void configureLinuxVulkanBackend(bool& useVulkan,
                                 QString& requestedVkIcd)
{
    QString rhiBackend = qEnvironmentVariable("BROCKDJ_RHI_BACKEND").trimmed().toLower();
    if (rhiBackend.isEmpty())
        rhiBackend = qEnvironmentVariable("QSG_RHI_BACKEND").trimmed().toLower();
    if (rhiBackend.isEmpty()) {
#if defined(Q_PROCESSOR_ARM_64)
        rhiBackend = QStringLiteral("auto");
#else
        rhiBackend = QStringLiteral("vulkan");
#endif
    }

    if (rhiBackend == "vulkan") {
        qputenv("QSG_RHI_BACKEND", "vulkan");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::Vulkan);
        useVulkan = true;
        qDebug() << "[startup] RHI backend forced to vulkan";
    } else if (rhiBackend == "opengl") {
        qputenv("QSG_RHI_BACKEND", "opengl");
        QQuickWindow::setGraphicsApi(QSGRendererInterface::OpenGL);
        qWarning() << "[startup] RHI backend forced to opengl (diagnostics only)";
    } else if (rhiBackend == "auto") {
        qDebug() << "[startup] RHI backend delegated to Qt";
    } else {
        qWarning() << "[startup] Unknown RHI backend value; preserving Qt backend selection:"
                   << rhiBackend;
    }

    if (!useVulkan)
        return;

    requestedVkIcd = qEnvironmentVariable("BROCKDJ_VK_ICD").trimmed();
    if (!requestedVkIcd.isEmpty())
        qputenv("VK_ICD_FILENAMES", requestedVkIcd.toUtf8());
}
#endif
}

void configureEmbeddedQmlEngine(QQmlEngine& engine)
{
    engine.addImportPath(QStringLiteral("qrc:/"));
}

int runApplication(int argc, char *argv[])
{
    bool startupCloseSmoke = false;
    bool startupEarlyCloseSmoke = false;
    bool terminalMode = false;
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (argument == QStringLiteral("--tui") || argument == QStringLiteral("--terminal")) {
            terminalMode = true;
            continue;
        }
        if (argument == QStringLiteral("--startup-close-smoke")
            || argument == QStringLiteral("--ci-startup-smoke-test")) {
            startupCloseSmoke = true;
            break;
        } else if (argument == QStringLiteral("--ci-startup-early-close-test")) {
            startupCloseSmoke = true;
            startupEarlyCloseSmoke = true;
            break;
        }
    }
    const bool startupFlx10Smoke = startupCloseSmoke && !startupEarlyCloseSmoke
        && qEnvironmentVariableIntValue("BROCKDJ_SMOKE_FLX10") == 1;

    if (terminalMode && !startupCloseSmoke) {
        if (!TerminalUi::supported()) {
            std::fprintf(stderr, "BrockDJ --tui needs an interactive terminal (stdin and stdout must be a terminal).\n");
            return 2;
        }
        // The terminal belongs to the interface: everything the program logs goes to a file.
        const QString logDirectory = QDir::homePath() + QStringLiteral("/.cache/BrockDJ");
        QDir().mkpath(logDirectory);
        const QByteArray logPath = (logDirectory + QStringLiteral("/tui.log")).toLocal8Bit();
        if (!std::freopen(logPath.constData(), "w", stderr) || !std::freopen(logPath.constData(), "a", stdout))
            return 2;
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("QSG_RHI_BACKEND");
        qputenv("BROCKDJ_RHI_BACKEND", "auto");
    }

    std::unique_ptr<QTemporaryDir> startupSmokeDirectory;
    if (startupCloseSmoke) {
        startupSmokeDirectory = std::make_unique<QTemporaryDir>();
        if (!startupSmokeDirectory->isValid()) {
            qCritical() << "[startup-smoke] Could not create isolated configuration directory";
            return 2;
        }
        const QString isolatedPath = startupSmokeDirectory->path();
        const QByteArray isolatedHome = isolatedPath.toLocal8Bit();
#if defined(Q_OS_WIN)
        const QString roamingPath = QDir(isolatedPath).filePath(QStringLiteral("AppData/Roaming"));
        // JUCE asks the Windows shell for AppData without requesting directory creation.
        if (!QDir().mkpath(roamingPath)) {
            qCritical() << "[startup-smoke] Could not create isolated AppData directory" << roamingPath;
            return 2;
        }
        qputenv("USERPROFILE", isolatedHome);
        qputenv("APPDATA", QDir::toNativeSeparators(roamingPath).toLocal8Bit());
#else
        qputenv("HOME", isolatedHome);
#endif
        qputenv("XDG_CONFIG_HOME", QDir(isolatedPath)
                                       .filePath(QStringLiteral("config")).toLocal8Bit());
        qputenv("XDG_DATA_HOME", QDir(isolatedPath)
                                     .filePath(QStringLiteral("data")).toLocal8Bit());
        qputenv("XDG_CACHE_HOME", QDir(isolatedPath)
                                      .filePath(QStringLiteral("cache")).toLocal8Bit());
        // The window lifecycle tests use isolated settings and no installed model.
        // Inference is exercised separately by the runtime and stem tests.
        qunsetenv("BROCKDJ_STEM_MODEL");
        qputenv("QT_QPA_PLATFORM", "offscreen");
        qputenv("QT_QUICK_BACKEND", "software");
        qunsetenv("QSG_RHI_BACKEND");
        qputenv("BROCKDJ_RHI_BACKEND", "auto");
    }

    bool useVulkan = false;
    QString requestedVkIcd;
    QElapsedTimer startupTimer;
    startupTimer.start();

    auto logStartupStep = [&startupTimer](const char* step) {
        qDebug() << "[startup]" << step << startupTimer.elapsed() << "ms";
    };

    qInfo("========================================");
    qInfo("BROCK DJ ENGINE - INITIAL BUILD TEST");
    qInfo("JUCE Version:   %s", juce::SystemStats::getJUCEVersion().toRawUTF8());
    qInfo("C++ Standard:   %lld", static_cast<long long>(__cplusplus));
    qInfo("========================================");

    qDebug() << "Essentia disabled by project policy; using internal analysis pipeline.";

    const QtMessageHandler previousHandler =
        qInstallMessageHandler(filteredMessageHandler);
    if (previousHandler != filteredMessageHandler)
        g_previousMessageHandler = previousHandler;
#if QT_VERSION >= QT_VERSION_CHECK(6, 7, 0)
    QQuickWindow::setTextRenderType(QQuickWindow::CurveTextRendering);
#else
    QQuickWindow::setTextRenderType(QQuickWindow::QtTextRendering);
#endif

    configureQtRuntimeDefaults();

#if defined(Q_OS_LINUX)
    // Keep desktop Vulkan as the default; ARM64 delegates backend selection to
    // Qt unless an explicit BrockDJ or Qt backend override is present.
    configureLinuxVulkanBackend(useVulkan, requestedVkIcd);
#endif
    // Must run before QGuiApplication; pairs with QT_QUICK_CONTROLS_STYLE above.
    QQuickStyle::setStyle(QStringLiteral("Basic"));

    // Qt 6.8 applies its environment override during construction and emits a warning.
    // Set the application default through the API before that point.
    QGuiApplication::setHighDpiScaleFactorRoundingPolicy(Qt::HighDpiScaleFactorRoundingPolicy::RoundPreferFloor);
    QGuiApplication app(argc, argv);
    if (terminalMode)
        app.setQuitOnLastWindowClosed(false);   // the window is hidden once the terminal interface runs
    const bool renderDiagnostics = renderDiagnosticsEnabled();
    if (renderDiagnostics) {
        QString requestedRhi = qEnvironmentVariable("BROCKDJ_RHI_BACKEND").trimmed();
        if (requestedRhi.isEmpty())
            requestedRhi = qEnvironmentVariable("QSG_RHI_BACKEND").trimmed();
        if (requestedRhi.isEmpty()) {
#if defined(Q_OS_LINUX) && defined(Q_PROCESSOR_ARM_64)
            requestedRhi = QStringLiteral("auto");
#elif defined(Q_OS_LINUX)
            requestedRhi = QStringLiteral("vulkan");
#else
            requestedRhi = QStringLiteral("Qt default");
#endif
        }
        qInfo() << "[render-diagnostics] Qt=" << qVersion()
                << "platform=" << QGuiApplication::platformName()
                << "session=" << qEnvironmentVariable("XDG_SESSION_TYPE")
                << "requestedRhi=" << requestedRhi
                << "renderLoop=" << qEnvironmentVariable("QSG_RENDER_LOOP", "default")
                << "pipelineCache=" << qEnvironmentVariable("BROCKDJ_VK_CACHE", "on")
                << "icdOverride=" << qEnvironmentVariable("VK_ICD_FILENAMES");
    }
#if defined(Q_OS_UNIX)
    PosixSignalHandler posixSignals;
    if (posixSignals.initialize()) {
        QObject::connect(&posixSignals, &PosixSignalHandler::shutdownRequested,
                         &app, [] {
            // main.qml rejects onClosing to show the interactive exit prompt, which
            // would cancel Qt 6's quit(). SIGINT/SIGTERM must terminate without a
            // prompt; ordered teardown still runs in shutdownApplication().
            for (QWindow* window : QGuiApplication::topLevelWindows())
                window->setProperty("allowDirectClose", true);
            QCoreApplication::quit();
        }, Qt::QueuedConnection);
    } else {
        qWarning() << "[startup] POSIX signal integration unavailable:"
                   << posixSignals.errorString();
    }
#endif
    logStartupStep("QGuiApplication created");

#if defined(Q_OS_LINUX)
    if (useVulkan) {
        if (!requestedVkIcd.isEmpty())
            qDebug() << "[startup] Vulkan ICD override:" << requestedVkIcd;
        const QString requestedVkApi = qEnvironmentVariable("BROCKDJ_VK_API").trimmed();
        if (!requestedVkApi.isEmpty()) {
            qWarning() << "[startup] BROCKDJ_VK_API is ignored: Qt owns the Vulkan instance"
                       << "and negotiates the API required by Qt Quick:" << requestedVkApi;
        }
        if (!qEnvironmentVariableIsEmpty("BROCKDJ_VK_ICD_AUTO")) {
            qWarning() << "[startup] BROCKDJ_VK_ICD_AUTO is obsolete;"
                       << "the Vulkan loader now selects the device unless BROCKDJ_VK_ICD is explicit";
        }
        qDebug() << "[startup] Vulkan instance ownership delegated to Qt Quick";
    }
#endif // Q_OS_LINUX

    // Load app icon from embedded QRC (generated by scripts/generate_icons.sh).
    // Multiple sizes let Qt pick the sharpest one for each use (taskbar, title bar, dock).
    {
        static constexpr std::array<int, 7> kIconSizes {16, 32, 48, 64, 128, 256, 512};
        QIcon appIcon;
        for (const int sz : kIconSizes) {
            const QString path = QStringLiteral(":/icons/%1.png").arg(sz);
            appIcon.addFile(path, QSize(sz, sz));
        }
        if (!appIcon.isNull())
            app.setWindowIcon(appIcon);
    }

    // Set a global default font with proper hinting strategy
    QFont defaultFont = app.font();
    defaultFont.setHintingPreference(QFont::PreferFullHinting);
    defaultFont.setStyleStrategy(QFont::PreferAntialias);
    app.setFont(defaultFont);

    juce::ScopedJuceInitialiser_GUI juceInit;
    logStartupStep("JUCE GUI initialised");

    auto& settingsManager = SettingsManager::getInstance();
    settingsManager.init(startupSmokeDirectory ? startupSmokeDirectory->path() : QString());
    logStartupStep("SettingsManager init done");

    AppConfig appConfig;
    appConfig.init(settingsManager.getConfigDirectoryPath());
    logStartupStep("AppConfig init done");
    QQmlApplicationEngine engine;
    configureEmbeddedQmlEngine(engine);

    ApplicationRuntime runtime;
    runtime.engine = &engine;
    runtime.settingsManager = &settingsManager;
    runtime.appConfig = &appConfig;
    runtime.parameterStore = std::make_unique<ParameterStore>();
    runtime.mediaIoScheduler = std::make_unique<MediaIoScheduler>();
    runtime.mediaIoScheduler->start();
    runtime.libraryManager = std::make_unique<LibraryManager>(*runtime.mediaIoScheduler);
    runtime.libraryDb = std::make_unique<LibraryDatabase>();
    runtime.libraryTableModel = std::make_unique<LibraryTableModel>();
    runtime.libraryAnalysisManager = std::make_unique<LibraryAnalysisManager>();
    runtime.deviceLibraryManager = std::make_unique<DeviceLibraryManager>(
        !startupCloseSmoke, nullptr);
    runtime.deviceLibraryManager->setLocalRbKeyDirectory(
        QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation));
    const auto applyUsbSettings = [&settingsManager, manager = runtime.deviceLibraryManager.get()] {
        manager->setUsbLibraryAccess(settingsManager.usbLibraryReadEnabled(),
                                     settingsManager.usbLibraryWriteEnabled());
    };
    applyUsbSettings();
    QObject::connect(&settingsManager, &SettingsManager::usbSettingsChanged,
                     runtime.deviceLibraryManager.get(), applyUsbSettings);
    const auto applyLocalRbSettings = [&settingsManager, manager = runtime.deviceLibraryManager.get()] {
        manager->configureLocalRb(settingsManager.getUiState("localRbEnabled", "1") == "1",
            settingsManager.getUiState("localRbAutoRefresh", "1") == "1",
            settingsManager.getUiState("localRbPath"), settingsManager.getUiState("localRbFrom"),
            settingsManager.getUiState("localRbTo"));
    };
    QObject::connect(&settingsManager, &SettingsManager::localRbSettingsChanged,
                     runtime.deviceLibraryManager.get(), applyLocalRbSettings);
    if (!startupCloseSmoke) applyLocalRbSettings();
    runtime.fxManager = std::make_unique<FxManager>();
    runtime.fxManager->setSoundColorAdjustEnabled(settingsManager.soundColorAdjustEnabled());
    QObject::connect(&settingsManager, &SettingsManager::soundColorAdjustEnabledChanged,
                     runtime.fxManager.get(), [&settingsManager, manager = runtime.fxManager.get()] {
                         manager->setSoundColorAdjustEnabled(settingsManager.soundColorAdjustEnabled());
                     });
    runtime.controlClock = std::make_unique<ControlClock>();
    runtime.linkManager = std::make_unique<LinkManager>(*runtime.controlClock);
    runtime.brockLink = std::make_unique<BrockLinkManager>();
    runtime.sysMonitor = std::make_unique<SystemMonitor>(*runtime.controlClock);
    runtime.cursorControl = std::make_unique<CursorControl>();
    runtime.uiScaleController = std::make_unique<UiScaleController>(&settingsManager);
    runtime.waveformZoomController = std::make_unique<WaveformZoomController>(&settingsManager);
    runtime.coverProvider = std::make_unique<CoverArtProvider>();
    runtime.coverProviderPtr = runtime.coverProvider.get();
    runtime.libraryCoverService = std::make_unique<LibraryCoverService>(
        runtime.coverProviderPtr, *runtime.mediaIoScheduler);
    runtime.mixerControl = std::make_unique<MixerControl>();
    runtime.mixerControl->attachSettingsManager(&settingsManager);
    runtime.mixerControl->attachParameterStore(runtime.parameterStore.get());
    runtime.audioDeviceService = std::make_unique<AudioDeviceService>();
    const auto audioCacheBudgetBytes = audioCacheBudgetBytesFromEnv();
    runtime.audioPageCache = std::make_unique<AudioPageCache>(audioCacheBudgetBytes);
    qInfo() << "[startup] Audio page cache budget:" << (audioCacheBudgetBytes / (1024ull * 1024ull))
            << "MB";
    settingsManager.setAudioDeviceService(runtime.audioDeviceService.get());
    QObject::connect(runtime.audioDeviceService.get(), &AudioDeviceService::configurationChanged,
                     &settingsManager, [&settingsManager, &runtime]() {
                         if (!runtime.audioDeviceService)
                             return;
                         settingsManager.persistActiveAudioConfiguration(
                             runtime.audioDeviceService->currentDeviceType(),
                             runtime.audioDeviceService->currentOutputDevice(),
                             runtime.audioDeviceService->currentSampleRate(),
                             runtime.audioDeviceService->currentBufferSize());
                     });
    runtime.audioEngine = std::make_unique<AudioEngine>(*runtime.audioPageCache);
    QObject::connect(runtime.audioDeviceService.get(), &AudioDeviceService::errorChanged,
                     &app, [&runtime]() {
                         if (runtime.rootObjectForStartup && runtime.audioDeviceService)
                             runtime.rootObjectForStartup->setProperty(
                                 "startupAudioError", runtime.audioDeviceService->lastError());
                     });
    runtime.renderPressurePolicy = std::make_unique<RenderPressurePolicy>(
        *runtime.controlClock, *runtime.audioDeviceService);
    QObject::connect(runtime.audioDeviceService.get(), &AudioDeviceService::configurationChanged,
                     &app, [&runtime, &app] {
                         QTimer::singleShot(50, &app, [&runtime] {
                             if (runtime.stopping || !runtime.audioEngine
                                 || !runtime.audioDeviceService
                                 || !runtime.audioDeviceService->manager().getCurrentAudioDevice()) {
                                 return;
                             }

                             AudioEngine::requestRealtimeThreadScheduling(
                                 audioRealtimePriorityFromEnv());
                             const auto status = AudioEngine::realtimeThreadSchedulingStatus();
                             switch (status.state) {
                             case platform::AudioThreadSchedulingState::Active:
                             case platform::AudioThreadSchedulingState::AlreadyRealtime:
                                 qInfo() << "[audio] realtime scheduling"
                                         << platform::audioThreadSchedulingStateName(status.state)
                                         << "priority=" << status.priority;
                                 break;
                             case platform::AudioThreadSchedulingState::PermissionDenied:
                                 qWarning() << "[audio] realtime scheduling unavailable; configure"
                                            << "RLIMIT_RTPRIO/CAP_SYS_NICE for BrockDJ. errno="
                                            << status.nativeError;
                                 break;
                             case platform::AudioThreadSchedulingState::WaitingForCallback:
                                 qWarning() << "[audio] realtime scheduling deferred;"
                                            << "the device callback has not started";
                                 break;
                             case platform::AudioThreadSchedulingState::Failed:
                                 qWarning() << "[audio] realtime scheduling request failed. errno="
                                            << status.nativeError;
                                 break;
                             case platform::AudioThreadSchedulingState::Unsupported:
                                 break;
                             }
                         });
                     });
    runtime.syncCoordinator = std::make_unique<engine::sync::SyncCoordinator>();
    ControlClock::Callbacks syncClockCallbacks;
    syncClockCallbacks.syncCoordinate = [&runtime](const ControlTickContext&) {
        if (!runtime.syncCoordinator)
            return;
        // One tempo master for the whole BROCKDJ Link network: it may be a deck
        // on another computer, which the local decks then follow.
        engine::sync::ExternalMasterInput external;
        if (runtime.brockLink && runtime.brockLink->enabled()) {
            if (const auto remote = runtime.brockLink->remoteMaster()) {
                external.present = true;
                external.manual = remote->manual;
                external.claimMs = remote->claimMs;
                auto& in = external.input;
                in.hasTrack = true;
                in.playing = remote->playing;
                in.trackBpm = remote->trackBpm;
                in.effectiveBpm = remote->effectiveBpm;
                in.playbackRate = remote->trackBpm > 0.0 ? remote->effectiveBpm / remote->trackBpm : 1.0;
                in.audiblePositionSeconds = remote->positionSec;
                in.beatPhase = remote->beatPhase;
                in.barPosition = remote->barPosition;
                in.beatPosition = remote->beatPhase;
                in.beatLengthSeconds = remote->beatLengthSec;
                in.keylockLatencySeconds = remote->keylockLatencySec;
                in.beatgridValid = true;
                in.downbeatValid = true;
                in.trackGeneration = remote->trackGeneration;
                in.transportGeneration = remote->trackGeneration;
            }
        }
        runtime.syncCoordinator->setExternalMaster(external);
        runtime.syncCoordinator->update();
    };
    runtime.syncClockRegistration = runtime.controlClock->registerCallbacks(
        std::move(syncClockCallbacks));
    runtime.syncCoordinator->setTightDoubleSyncEnabled(settingsManager.tightDoubleSync());
    QObject::connect(&settingsManager, &SettingsManager::tightDoubleSyncChanged,
                     runtime.linkManager.get(),
                     [&runtime, &settingsManager]() {
                         if (runtime.syncCoordinator)
                             runtime.syncCoordinator->setTightDoubleSyncEnabled(
                                 settingsManager.tightDoubleSync());
                     });
    const auto publishLinkSnapshot = [&runtime]() {
        if (!runtime.syncCoordinator || !runtime.linkManager)
            return;
        const auto previous = runtime.syncCoordinator->snapshot();
        engine::sync::LinkSyncSnapshot link;
        link.enabled = runtime.linkManager->enabled();
        link.numPeers = runtime.linkManager->numPeers();
        link.bpm = runtime.linkManager->bpm();
        link.beat = runtime.linkManager->beat();
        link.phase = runtime.linkManager->phase();
        link.generation = previous.stateGeneration + 1;
        runtime.syncCoordinator->setLinkSnapshot(link);
    };
    QObject::connect(runtime.linkManager.get(), &LinkManager::enabledChanged, publishLinkSnapshot);
    QObject::connect(runtime.linkManager.get(), &LinkManager::bpmChanged, publishLinkSnapshot);
    QObject::connect(runtime.linkManager.get(), &LinkManager::beatChanged, publishLinkSnapshot);
    QObject::connect(runtime.linkManager.get(), &LinkManager::phaseChanged, publishLinkSnapshot);
    QObject::connect(runtime.linkManager.get(), &LinkManager::numPeersChanged, publishLinkSnapshot);
    publishLinkSnapshot();
    QObject::connect(runtime.audioDeviceService.get(), &AudioDeviceService::routingChanged,
                     [](int master, int booth, int headphones) {
                         AudioEngine::setOutputRouting(master, booth, headphones);
                     });
    const auto applyRuntimeBackgroundProfile = [&runtime](Qt::ApplicationState state) {
        // Keep realtime control/display ticks alive while unfocused. Hard
        // throttling is only for truly hidden/suspended app states.
        const bool backgroundMode = state == Qt::ApplicationHidden
            || state == Qt::ApplicationSuspended;
        if (runtime.controlClock)
            runtime.controlClock->setBackgroundMode(backgroundMode);
        if (runtime.renderPressurePolicy)
            runtime.renderPressurePolicy->setApplicationActive(!backgroundMode);
        const bool throttleBackgroundWork = backgroundMode
            || (runtime.renderPressurePolicy
                && !runtime.renderPressurePolicy->waveformRasterWorkEnabled());
        for (DjEngine* deck : {runtime.deckA.get(), runtime.deckB.get(),
                               runtime.deckC.get(), runtime.deckD.get()}) {
            if (deck)
                deck->setBackgroundOptimizationEnabled(throttleBackgroundWork);
        }
    };
    QObject::connect(&app, &QGuiApplication::applicationStateChanged,
                     &app, applyRuntimeBackgroundProfile);
    applyRuntimeBackgroundProfile(app.applicationState());
    QObject::connect(runtime.renderPressurePolicy.get(),
                     &RenderPressurePolicy::tierChanged,
                     &app,
                     [&app, applyRuntimeBackgroundProfile]() {
                         applyRuntimeBackgroundProfile(app.applicationState());
                     });

    engine.addImageProvider("trackpreview", LibraryPreviewPlayer::createWaveformImageProvider());
    engine.addImageProvider("coverart", runtime.coverProvider.release());
    logStartupStep("Cover art provider installed");

    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::SettingsManager, &settingsManager);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::AppConfig, &appConfig);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::DeckA, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::DeckB, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::DeckC, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::DeckD, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::LibraryManager, runtime.libraryManager.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::LibraryDatabase, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::LibraryModel, runtime.libraryTableModel.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::LibraryAnalyzer, runtime.libraryAnalysisManager.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::DeviceLibraryManager, runtime.deviceLibraryManager.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::FxManager, runtime.fxManager.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::LinkManager, runtime.linkManager.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::BrockLink, runtime.brockLink.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::SystemMonitor, runtime.sysMonitor.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::ParameterStore, runtime.parameterStore.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::MidiManager, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::ControllerManager, nullptr);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::CursorControl, runtime.cursorControl.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::UiScaleController, runtime.uiScaleController.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::WaveformZoomController, runtime.waveformZoomController.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::RenderPressurePolicy, runtime.renderPressurePolicy.get());
    qmlRegisterSingletonInstance("BrockDJ.Mixer", 1, 0, "Control", runtime.mixerControl.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::MixerControl, runtime.mixerControl.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::ControlClock, runtime.controlClock.get());
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::LibraryCover, runtime.libraryCoverService.get());

    const auto url = QUrl(u"qrc:/DJSoftware/src/qml/main.qml"_s);
    if (qEnvironmentVariableIsSet("BROCKDJ_TEST_DUAL_START"))
        settingsManager.setInstanceState(QStringLiteral("dualScreen"), QStringLiteral("1"));
    runtime.dualScreen = std::make_unique<DualScreenController>(&engine, url, &settingsManager);
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::DualScreen, runtime.dualScreen.get());
    {
        // Song requests from guests (off until the DJ switches it on in the settings).
        const QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
        QDir().mkpath(configDir);
        runtime.songRequests = std::make_unique<SongRequestController>(
            &settingsManager, QDir(configDir).filePath(QStringLiteral("song-requests.json")));
        runtime.songRequests->setLibrary(runtime.libraryDb.get());
        ApplicationLifecycle::setQmlContextProperty(
            engine, QmlContextProperty::SongRequests, runtime.songRequests.get());
    }
    bool startupSmokeReady = false;
    std::atomic_bool startupSoftwareFrameRendered{false};
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreated,
                     &app, [url](QObject* obj, const QUrl& objUrl) {
        if (!obj && url == objUrl)
            QCoreApplication::exit(-1);
    }, Qt::QueuedConnection);

    auto initialiseRuntime = [&]() {
        if (runtime.runtimeInitStarted || runtime.stopping)
            return;
        if (startupCloseSmoke
            && !startupSoftwareFrameRendered.load(std::memory_order_acquire)) {
            qCritical() << "[startup-smoke] Qt Quick did not render a software frame";
            app.exit(2);
            return;
        }
        runtime.runtimeInitStarted = true;

        if (!runtime.libraryDb->open())
            qWarning() << "[main] LibraryDatabase failed to open – library features disabled.";
        logStartupStep("LibraryDatabase open attempted");

        runtime.libraryDb->setTableModel(runtime.libraryTableModel.get());

        QObject::connect(runtime.libraryDb.get(), &LibraryDatabase::trackMetaChanged,
                         runtime.libraryTableModel.get(), &LibraryTableModel::refreshMetaForTrack);

        runtime.libraryAnalysisManager->setLibraryDatabase(runtime.libraryDb.get());
        ApplicationLifecycle::setQmlContextProperty(
            engine, QmlContextProperty::LibraryDatabase, runtime.libraryDb.get());

        runtime.libraryTableModel->refresh();
        logStartupStep("LibraryTableModel refreshed");

        if (runtime.rootObjectForStartup)
            runtime.rootObjectForStartup->setProperty("startupLibraryReady", true);

        QTimer::singleShot(0, &app, [&]() {
            if (runtime.stopping)
                return;
            runtime.deckA = std::make_unique<DjEngine>(*runtime.audioDeviceService, *runtime.audioPageCache,
                                                       runtime.audioEngine->deck(0),
                                                       *runtime.controlClock,
                                                       *runtime.syncCoordinator, 0);
            runtime.deckB = std::make_unique<DjEngine>(*runtime.audioDeviceService, *runtime.audioPageCache,
                                                       runtime.audioEngine->deck(1),
                                                       *runtime.controlClock,
                                                       *runtime.syncCoordinator, 1);
            runtime.deckC = std::make_unique<DjEngine>(*runtime.audioDeviceService, *runtime.audioPageCache,
                                                       runtime.audioEngine->deck(2),
                                                       *runtime.controlClock,
                                                       *runtime.syncCoordinator, 2);
            runtime.deckD = std::make_unique<DjEngine>(*runtime.audioDeviceService, *runtime.audioPageCache,
                                                       runtime.audioEngine->deck(3),
                                                       *runtime.controlClock,
                                                       *runtime.syncCoordinator, 3);
            applyRuntimeBackgroundProfile(app.applicationState());
            logStartupStep("DjEngines constructed");

            for (const auto [deck, name] : std::array<std::pair<DjEngine*, const char*>, 4>{{
                    {runtime.deckA.get(), "deckA"}, {runtime.deckB.get(), "deckB"},
                    {runtime.deckC.get(), "deckC"}, {runtime.deckD.get(), "deckD"}}})
                deck->setCoverArtProvider(runtime.coverProviderPtr, name);

            ApplicationLifecycle::setQmlContextProperty(
                engine, QmlContextProperty::DeckA, runtime.deckA.get());
            ApplicationLifecycle::setQmlContextProperty(
                engine, QmlContextProperty::DeckB, runtime.deckB.get());
            ApplicationLifecycle::setQmlContextProperty(
                engine, QmlContextProperty::DeckC, runtime.deckC.get());
            ApplicationLifecycle::setQmlContextProperty(
                engine, QmlContextProperty::DeckD, runtime.deckD.get());
            if (runtime.dualScreen)
                runtime.dualScreen->setDecks(runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get());

            if (runtime.brockLink && runtime.settingsManager) {
                auto* link = runtime.brockLink.get();
                auto* settings = runtime.settingsManager;
                link->setStateProvider([&runtime, decks = std::array<DjEngine*, 4>{
                                            runtime.deckA.get(), runtime.deckB.get(),
                                            runtime.deckC.get(), runtime.deckD.get()}](int index)
                                           -> std::optional<brocklink::DeckState> {
                    if (index < 0 || index >= 4)
                        return std::nullopt;
                    auto state = brocklink::sampleDeck(decks[static_cast<std::size_t>(index)]);
                    // Tell the network whether this deck is the tempo master and since when.
                    if (state && runtime.syncCoordinator) {
                        const auto claim = runtime.syncCoordinator->localMasterClaim();
                        if (claim.active && claim.deckIndex == index) {
                            state->isMaster = true;
                            state->masterManual = claim.manual;
                            state->masterClaimMs = claim.claimMs;
                        }
                    }
                    return state;
                });
                link->setManualRole(settings->getInstanceState("brockLinkRole", "auto"));
                link->setSlotBase(settings->getInstanceState("brockLinkSlotBase", "-1").toInt());
                const auto persist = [link, settings] {
                    settings->setInstanceState("brockLinkEnabled", link->enabled() ? "1" : "0");
                    settings->setInstanceState("brockLinkRole", link->manualRole());
                    settings->setInstanceState("brockLinkSlotBase", QString::number(link->slotBase()));
                    settings->setInstanceState("brockLinkControlScope", link->controlScope());
                    settings->setInstanceState("brockLinkMode", link->linkMode());
                    settings->setInstanceState("brockLinkAcceptControl", link->acceptRemoteControl() ? "1" : "0");
                    settings->setInstanceState("brockLinkAcceptLoads", link->acceptRemoteLoads() ? "1" : "0");
                };
                // The pairing code lives in the shared config folder, so every instance on this
                // computer pairs automatically; other computers join once with the code.
                link->setKeyFile(settings->getConfigDirectoryPath() + QStringLiteral("/brocklink.key"));
                link->setControlScope(settings->getInstanceState("brockLinkControlScope", "local"));
                link->setLinkMode(settings->getInstanceState("brockLinkMode",
                    settings->getUiState("brockLinkControllerOnly", "0") == "1" ? "remote" : "independent"));
                QObject::connect(link, &BrockLinkManager::linkModeChanged, link, persist);
                link->setAcceptRemoteControl(settings->getInstanceState("brockLinkAcceptControl", "1") == "1");
                link->setAcceptRemoteLoads(settings->getInstanceState("brockLinkAcceptLoads", "1") == "1");
                QObject::connect(link, &BrockLinkManager::controlSettingsChanged, link, persist);
                QObject::connect(link, &BrockLinkManager::acceptRemoteLoadsChanged, link, persist);
                QObject::connect(link, &BrockLinkManager::enabledChanged, link, persist);
                QObject::connect(link, &BrockLinkManager::roleChanged, link, persist);
                QObject::connect(link, &BrockLinkManager::slotsChanged, link, persist);
                QObject::connect(link, &BrockLinkManager::slotBaseChanged, link, persist);
                link->setSyncOffsetMs(settings->getInstanceState("brockLinkSyncOffsetMs", "0").toDouble());
                QObject::connect(link, &BrockLinkManager::syncOffsetChanged, link, [settings, link]() {
                    settings->setInstanceState("brockLinkSyncOffsetMs", QString::number(link->syncOffsetMs(), 'f', 1));
                });
                link->setSettingsSync(settings->getInstanceState("brockLinkSyncSettings", "0") == "1");
                QObject::connect(link, &BrockLinkManager::settingsSyncChanged, link, [settings, link]() {
                    settings->setInstanceState("brockLinkSyncSettings", link->settingsSync() ? "1" : "0");
                });
                QObject::connect(settings, &SettingsManager::syncableSettingChanged, link,
                                 [link](const QString& key, const QString& value, qint64 stamp) {
                                     link->publishSetting(key, value, stamp);
                                 });
                QObject::connect(link, &BrockLinkManager::remoteSetting, settings,
                                 [settings](const QString& key, const QString& value, qint64 stamp) {
                                     settings->applyRemoteSetting(key, value, stamp);
                                 });
                // A computer joined (or sync was switched on): share what we have, twice,
                // since the newcomer may not know us yet when the first copy arrives.
                const auto shareAll = [settings, link]() {
                    for (const QVariant& entry : settings->syncableSnapshot()) {
                        const auto map = entry.toMap();
                        link->publishSetting(map.value("key").toString(), map.value("value").toString(),
                                             map.value("stamp").toLongLong());
                    }
                };
                QObject::connect(link, &BrockLinkManager::peerJoined, link, [shareAll]() {
                    shareAll();
                    QTimer::singleShot(1500, shareAll);
                });
                // The track library of this instance can be browsed by linked players, and the
                // libraries of linked players show up as sources in the library.
                link->setShareLibrary(settings->getInstanceState("brockLinkShareLibrary", "1") == "1");
                QObject::connect(link, &BrockLinkManager::shareLibraryChanged, link, [settings, link]() {
                    settings->setInstanceState("brockLinkShareLibrary", link->shareLibrary() ? "1" : "0");
                });
                if (auto* db = runtime.libraryDb.get())
                {
                    link->setCatalogProvider([db] { return db->linkCatalog(); });
                    link->setAnalysisProvider([db](const QString& path) { return db->linkAnalysisForPath(path); });
                }
                {
                    // Which file a deck has loaded (a computer without audio shows the same deck).
                    link->setDeckPathProvider([decks = std::array<DjEngine*, 4>{
                                                   runtime.deckA.get(), runtime.deckB.get(),
                                                   runtime.deckC.get(), runtime.deckD.get()}](int index) -> QString {
                        return index >= 0 && index < 4 && decks[static_cast<std::size_t>(index)]
                            ? decks[static_cast<std::size_t>(index)]->trackFilePath() : QString();
                    });
                    link->setWaveformProvider([decks = std::array<DjEngine*, 4>{
                                                   runtime.deckA.get(), runtime.deckB.get(),
                                                   runtime.deckC.get(), runtime.deckD.get()}](int index) -> QByteArray {
                        return index >= 0 && index < 4 ? brocklink::buildWaveformOverview(decks[static_cast<std::size_t>(index)])
                                                       : QByteArray();
                    });
                    new BrockLinkMirror(link, {runtime.deckA.get(), runtime.deckB.get(),
                                               runtime.deckC.get(), runtime.deckD.get()}, link);
                    // A computer that plays no audio (remote / following a main device) is
                    // silent for real: no output, and its decks refuse to start playback.
                    const auto applySilence = [link, mixer = runtime.mixerControl.get(), decks = std::array<DjEngine*, 4>{
                                                   runtime.deckA.get(), runtime.deckB.get(),
                                                   runtime.deckC.get(), runtime.deckD.get()}]() {
                        const bool silent = link->enabled() && link->controllerOnly();
                        AudioEngine::setOutputSilenced(silent);
                        if (mixer) {
                            if (silent)
                                mixer->setRemoteSink([link](const QString& id, float value) {
                                    if (link)
                                        link->forwardControl(id, static_cast<double>(value), false);
                                });
                            else
                                mixer->setRemoteSink({});
                        }
                        for (DjEngine* deck : decks) {
                            if (!deck)
                                continue;
                            deck->setLinkPlaybackBlocked(silent);
                            // On-screen transport, cue, pads and loops drive the audio computer.
                            if (silent)
                                deck->setLinkActionSink([link](int deckIndex, const char* action, double value) {
                                    return link && link->forwardDeckAction(deckIndex, QString::fromLatin1(action), value);
                                });
                            else
                                deck->setLinkActionSink({});
                            // Anything loaded on a deck here (drop, library, controller) goes to the audio computer.
                            if (silent)
                                deck->setLinkLoadSink([link](int deckIndex, const QString& path) {
                                    return link && link->sendLoadToSlot(deckIndex, path);
                                });
                            else
                                deck->setLinkLoadSink({});
                        }
                    };
                    QObject::connect(link, &BrockLinkManager::controllerOnlyChanged, link, applySilence);
                    QObject::connect(link, &BrockLinkManager::enabledChanged, link, applySilence);
                    applySilence();
                    // A track sent by another player comes with that player's analysis: the deck plays it
                    // read-only with the beat grid, cues and loops of the sender; nothing is analysed or stored.
                    QObject::connect(link, &BrockLinkManager::loadWithAnalysisRequested, link,
                                     [decks = std::array<DjEngine*, 4>{
                                          runtime.deckA.get(), runtime.deckB.get(),
                                          runtime.deckC.get(), runtime.deckD.get()}](
                                         int index, const QString& path, const QVariantMap& analysis,
                                         const QString& instance, const QString& remotePath, const QString&) {
                        DjEngine* deck = index >= 0 && index < 4 ? decks[static_cast<std::size_t>(index)] : nullptr;
                        if (!deck || deck->isPlaying())
                            return;
                        deck->loadExternalTrack(BrockLinkMirror::externalRequest(analysis, path, instance, remotePath));
                    });
                    // The audio computer runs what a remote computer asks for on its decks.
                    QObject::connect(link, &BrockLinkManager::remoteDeckAction, link,
                                     [decks = std::array<DjEngine*, 4>{
                                          runtime.deckA.get(), runtime.deckB.get(),
                                          runtime.deckC.get(), runtime.deckD.get()}](int index, const QString& action, double value) {
                        DjEngine* deck = index >= 0 && index < 4 ? decks[static_cast<std::size_t>(index)] : nullptr;
                        if (!deck)
                            return;
                        const int number = static_cast<int>(std::lround(value));
                        using Action = std::function<void(DjEngine&, double, int)>;
                        static const QHash<QString, Action> actions {
                            {"togglePlay", [](DjEngine& d, double, int) { d.togglePlay(); }},
                            {"cueButtonPress", [](DjEngine& d, double, int) { d.cueButtonPress(); }},
                            {"cueButtonRelease", [](DjEngine& d, double, int) { d.cueButtonRelease(); }},
                            {"pressHotCuePad", [](DjEngine& d, double, int n) { d.pressHotCuePad(n); }},
                            {"releaseHotCuePad", [](DjEngine& d, double, int n) { d.releaseHotCuePad(n); }},
                            {"storeHotCue", [](DjEngine& d, double, int n) { d.storeHotCue(n); }},
                            {"triggerHotCue", [](DjEngine& d, double, int n) { d.triggerHotCue(n); }},
                            {"triggerCuePad", [](DjEngine& d, double, int n) { d.triggerCuePad(n); }},
                            {"storeCuePad", [](DjEngine& d, double, int n) { d.storeCuePad(n); }},
                            {"setLoopIn", [](DjEngine& d, double, int) { d.setLoopIn(); }},
                            {"setLoopOut", [](DjEngine& d, double, int) { d.setLoopOut(); }},
                            {"setLoop4Beats", [](DjEngine& d, double, int) { d.setLoop4Beats(); }},
                            {"toggleLoop4Beats", [](DjEngine& d, double, int) { d.toggleLoop4Beats(); }},
                            {"setBeatLoop", [](DjEngine& d, double v, int) { d.setBeatLoop(v); }},
                            {"reactivateLoop", [](DjEngine& d, double, int) { d.reactivateLoop(); }},
                            {"deactivateLoop", [](DjEngine& d, double, int) { d.deactivateLoop(); }},
                            {"clearLoop", [](DjEngine& d, double, int) { d.clearLoop(); }},
                            {"halveLoopLength", [](DjEngine& d, double, int) { d.halveLoopLength(); }},
                            {"doubleLoopLength", [](DjEngine& d, double, int) { d.doubleLoopLength(); }},
                            {"beatJump", [](DjEngine& d, double v, int) { d.beatJump(v); }},
                            {"beginSlipLoop", [](DjEngine& d, double v, int) { d.beginSlipLoop(v); }},
                            {"endSlipLoop", [](DjEngine& d, double, int) { d.endSlipLoop(); }},
                            {"reSync", [](DjEngine& d, double, int) { d.reSync(); }},
                            {"setSyncEnabled", [](DjEngine& d, double v, int) { d.setSyncEnabled(v >= 0.5); }},
                            {"setReverse", [](DjEngine& d, double v, int) { d.setReverse(v >= 0.5); }},
                            {"setTempoPercent", [](DjEngine& d, double v, int) { d.setTempoPercent(v); }},
                            {"setTempoRangePercent", [](DjEngine& d, double v, int) { d.setTempoRangePercent(v); }},
                            {"setKeySemitoneOffset", [](DjEngine& d, double v, int) { d.setKeySemitoneOffset(v); }},
                        };
                        if (const auto found = actions.constFind(action); found != actions.cend())
                            (*found)(*deck, value, number);
                    });
                }
                if (auto* devices = runtime.deviceLibraryManager.get()) {
                    const auto nameOf = [link](const QString& id) {
                        for (const QVariant& value : link->peers()) {
                            const auto peer = value.toMap();
                            if (peer.value("id").toString() == id)
                                return peer.value("name").toString();
                        }
                        return QObject::tr("Linked player");
                    };
                    auto known = std::make_shared<QSet<QString>>();
                    auto loaded = std::make_shared<QSet<QString>>();
                    const auto syncPeers = [link, devices, known, loaded]() {
                        QSet<QString> now;
                        for (const QVariant& value : link->peers()) {
                            const auto peer = value.toMap();
                            if (!peer.value("sharesLibrary").toBool())
                                continue;
                            const QString id = peer.value("id").toString();
                            now.insert(id);
                            if (known->contains(id))
                                continue;
                            // Nothing is transferred yet: the list is fetched when the library is opened.
                            devices->setLinkLibraryStatus(id, peer.value("name").toString(),
                                                          QObject::tr("Open to load the library"));
                        }
                        for (const QString& id : std::as_const(*known))
                            if (!now.contains(id)) {
                                devices->removeLinkLibrary(id);
                                loaded->remove(id);
                            }
                        *known = now;
                    };
                    QObject::connect(link, &BrockLinkManager::peersChanged, devices, syncPeers);
                    QObject::connect(link, &BrockLinkManager::peerCatalogReady, devices,
                                     [devices, loaded](const QString& id, const QString& name, const QVariantList& rows) {
                                         loaded->insert(id);
                                         devices->setLinkLibrary(id, name, rows);
                                     });
                    QObject::connect(link, &BrockLinkManager::peerCatalogUnchanged, devices,
                                     [devices, loaded](const QString& id) {
                                         loaded->insert(id);
                                         devices->linkLibraryUnchanged(id);
                                     });
                    QObject::connect(link, &BrockLinkManager::peerCatalogFailed, devices,
                                     [devices, nameOf](const QString& id, const QString& reason) {
                                         devices->setLinkLibraryStatus(id, nameOf(id), reason);
                                     });
                    QObject::connect(devices, &DeviceLibraryManager::linkLibraryRefreshRequested, link,
                                     [link](const QString& id) { link->requestCatalog(id); });
                    // A track of a linked library is fetched first, then loaded like a local file.
                    auto waiting = std::make_shared<QHash<QString, QStringList>>();
                    const auto deckForLetter = [&runtime](const QString& letter) -> DjEngine* {
                        return letter == "A" ? runtime.deckA.get() : letter == "B" ? runtime.deckB.get()
                             : letter == "C" ? runtime.deckC.get() : letter == "D" ? runtime.deckD.get() : nullptr;
                    };
                    QObject::connect(devices, &DeviceLibraryManager::linkTrackRequested, link,
                                     [link, waiting](const QString& id, const QString& path, const QString& letter) {
                                         const QString key = id + QLatin1Char('|') + path;
                                         (*waiting)[key].append(letter);
                                         // The peer's analysis comes first, so the deck plays the
                                         // file with it instead of analysing and storing it here.
                                         link->requestTrackAnalysis(id, path);
                                     });
                    auto analyses = std::make_shared<QHash<QString, QVariantMap>>();
                    QObject::connect(link, &BrockLinkManager::peerAnalysisReady, devices,
                                     [link, analyses, waiting](const QString& id, const QString& path, const QVariantMap& analysis) {
                                         if (!waiting->contains(id + QLatin1Char('|') + path))
                                             return; // not a deck load of ours (e.g. a mirrored deck)
                                         analyses->insert(id + QLatin1Char('|') + path, analysis);
                                         link->requestTrackFile(id, path);
                                     });
                    QObject::connect(link, &BrockLinkManager::peerAnalysisFailed, devices,
                                     [link, waiting](const QString& id, const QString& path, const QString&) {
                                         if (!waiting->contains(id + QLatin1Char('|') + path))
                                             return;
                                         link->requestTrackFile(id, path); // the peer has nothing: plain load
                                     });
                    // "send:<instance>:<slot>" entries hand the fetched file on to a player of a third
                    // instance. If that instance owns the file it loads it from its own path.
                    QObject::connect(devices, &DeviceLibraryManager::linkSendRequested, link,
                                     [link, waiting](const QString& owner, const QString& path,
                                                     const QString& target, int slot) {
                                         if (owner == target) {
                                             link->sendLoad(target, slot, path);
                                             return;
                                         }
                                         (*waiting)[owner + QLatin1Char('|') + path]
                                             .append(QStringLiteral("send:%1:%2").arg(target).arg(slot));
                                         // The owner's analysis first: it is passed on with the track.
                                         link->requestTrackAnalysis(owner, path);
                                     });
                    QObject::connect(link, &BrockLinkManager::peerTrackFetched, devices,
                                     [link, waiting, analyses, deckForLetter](const QString& id, const QString& path, const QString& local) {
                                         const QString key = id + QLatin1Char('|') + path;
                                         QVariantMap analysis = analyses->take(key);
                                         for (const QString& letter : waiting->take(key)) {
                                             if (letter.startsWith(QLatin1String("send:"))) {
                                                 const QStringList part = letter.split(u':');
                                                 if (part.size() == 3) {
                                                     link->offerAnalysis(path, analysis);
                                                     link->sendLoadAnnounced(part[1], part[2].toInt(), local, path);
                                                 }
                                             } else if (auto* deck = deckForLetter(letter)) {
                                                 if (analysis.value("beats").toList().isEmpty()) {
                                                     deck->loadTrack(local);
                                                     continue;
                                                 }
                                                 // Read-only: the peer's beat grid and cues are used as they
                                                 // are; nothing is analysed or written to this library.
                                                 deck->loadExternalTrack(
                                                     BrockLinkMirror::externalRequest(analysis, local, id, path));
                                             }
                                         }
                                     });
                    QObject::connect(link, &BrockLinkManager::peerTrackFailed, devices,
                                     [waiting, deckForLetter](const QString& id, const QString& path, const QString& reason) {
                                         for (const QString& letter : waiting->take(id + QLatin1Char('|') + path))
                                             if (auto* deck = deckForLetter(letter))
                                                 deck->reportTrackLoadError(reason);
                                     });
                }
                link->setEnabled(settings->getInstanceState("brockLinkEnabled", settings->getUiState("brockLinkEnabled", "0")) == "1");
            }

            if (!startupCloseSmoke || startupFlx10Smoke) {
                auto* midi = new MidiControllerManager(runtime.parameterStore.get(),
                                                       *runtime.controlClock, &app);
                QQmlEngine::setObjectOwnership(midi, QQmlEngine::CppOwnership);
                runtime.midiManager = midi;
                if (midi->hasActiveMidiInput())
                    runtime.mixerControl->restoreControllerCrossfaderPosition();
                runtime.midiManager->connectDecks(
                    runtime.deckA.get(), runtime.deckB.get(),
                    runtime.deckC.get(), runtime.deckD.get());
                if (runtime.brockLink) {
                    // BROCKDJ Link: a controller here can drive decks owned by
                    // other instances, and receive parameters from theirs.
                    QPointer<BrockLinkManager> link = runtime.brockLink.get();
                    midi->setParameterRouter([link](const QString& id, float value, int method, bool jog)
                                                 -> std::optional<QString> {
                        if (!link)
                            return id;
                        const auto route = link->routeParameter(id, value, method, jog);
                        if (route.forwarded)
                            return std::nullopt;
                        return route.localParamId;
                    });
                    QObject::connect(link.data(), &BrockLinkManager::remoteParameter, midi,
                                     [midi](const QString& id, float value, int method, bool jog) {
                                         midi->injectRemoteParameter(id, value, method, jog);
                                     });
                }
                ApplicationLifecycle::setQmlContextProperty(
                    engine, QmlContextProperty::MidiManager, runtime.midiManager.data());

                runtime.controllerManager = std::make_unique<ControllerIntegrationManager>(
                    *runtime.controlClock);
                runtime.controllerManager->setDecks(runtime.deckA.get(), runtime.deckB.get(),
                                                    runtime.deckC.get(), runtime.deckD.get());
                runtime.controllerManager->setMidiManager(midi);
                QObject::connect(runtime.controllerManager.get(), &ControllerIntegrationManager::flx10StatusChanged,
                                 midi, [midi, controller = runtime.controllerManager.get()] {
                                     midi->setFlx10HidKeepAlive(controller->flx10KeepAliveActive());
                                 });
                ApplicationLifecycle::setQmlContextProperty(
                    engine, QmlContextProperty::ControllerManager, runtime.controllerManager.get());
                QObject::connect(&settingsManager,
                                 &SettingsManager::controllerSettingsChanged,
                                 runtime.controllerManager.get(),
                                 [&settingsManager, controller = runtime.controllerManager.get()] {
                                     controller->setFlx10DisplayOnly(settingsManager.flx10DisplayOnly());
                                     controller->setFlx10Enabled(
                                         settingsManager.flx10ControllerSupportEnabled());
                                 });
                runtime.controllerManager->setFlx10DisplayOnly(
                    settingsManager.flx10DisplayOnly() || startupFlx10Smoke);
                runtime.controllerManager->setFlx10Enabled(
                    settingsManager.flx10ControllerSupportEnabled() || startupFlx10Smoke);
                QObject::connect(&settingsManager,
                                 &SettingsManager::controllerSettingsChanged,
                                 midi,
                                 [&settingsManager, midi] {
                                     midi->setFlx10HostUsbPort(
                                         settingsManager.flx10HostUsbPort());
                                 });
                midi->setFlx10HostUsbPort(settingsManager.flx10HostUsbPort());
            } else {
                qInfo() << "[startup-smoke] MIDI and controller hardware discovery skipped";
            }

            const auto applyTimeStretchBackend = [&runtime, &settingsManager] {
                const auto backend = timeStretchBackendForSetting(settingsManager.timeStretchBackend());
                for (DjEngine* deck : {runtime.deckA.get(), runtime.deckB.get(),
                                       runtime.deckC.get(), runtime.deckD.get()})
                    deck->audioEndpoint().setTimeStretchBackend(backend);
            };
            QObject::connect(&settingsManager, &SettingsManager::timeStretchBackendChanged,
                             &app, applyTimeStretchBackend);
            applyTimeStretchBackend();

            for (DjEngine* deck : {runtime.deckA.get(), runtime.deckB.get(),
                                   runtime.deckC.get(), runtime.deckD.get()}) {
                deck->setLibraryDatabase(runtime.libraryDb.get());
                QObject::connect(runtime.deviceLibraryManager.get(), &DeviceLibraryManager::deckLoadFailed,
                    deck, [deck, &runtime](const QString& letter, const QString& message) {
                        const auto target = letter == "A" ? runtime.deckA.get() : letter == "B" ? runtime.deckB.get()
                            : letter == "C" ? runtime.deckC.get() : letter == "D" ? runtime.deckD.get() : nullptr;
                        if (target == deck)
                            deck->reportTrackLoadError(message);
                    });
                QObject::connect(deck, &DjEngine::usbEditsRequested,
                    runtime.deviceLibraryManager.get(), &DeviceLibraryManager::requestUsbEdits);
                QObject::connect(runtime.deviceLibraryManager.get(), &DeviceLibraryManager::usbEditsFinished,
                    deck, &DjEngine::acceptUsbEditResult);
                QObject::connect(&settingsManager, &SettingsManager::usbSettingsChanged,
                    deck, &DjEngine::refreshUsbEditAccess);
                deck->setLibraryCoverService(runtime.libraryCoverService.get());
                QObject::connect(runtime.libraryAnalysisManager.get(),
                                 &LibraryAnalysisManager::waveformInvalidationStarted,
                                 deck, &DjEngine::beginWaveformReanalysis);
                QObject::connect(runtime.libraryAnalysisManager.get(),
                                 &LibraryAnalysisManager::waveformInvalidationFinished,
                                 deck, &DjEngine::finishWaveformReanalysis);
                QObject::connect(runtime.deviceLibraryManager.get(),
                                 &DeviceLibraryManager::deviceRemoved,
                                 deck, &DjEngine::externalSourceUnavailable);
                QObject::connect(runtime.deviceLibraryManager.get(),
                                 &DeviceLibraryManager::deviceEjectFinished,
                                 deck, [deck](const QString& sourceId, bool success) {
                    deck->finishUsbEjectPreparation(sourceId);
                    if (success)
                        deck->externalSourceUnavailable(sourceId);
                });
            }

            runtime.fxManager->registerEngines(runtime.deckA.get(), runtime.deckB.get(),
                                               runtime.deckC.get(), runtime.deckD.get());
            if (runtime.midiManager)
                runtime.midiManager->connectFxManager(runtime.fxManager.get());

            runtime.deviceLibraryManager->setEjectGuard([&runtime](const QString& sourceId, const QString& mountPath)
                -> std::optional<QString> {
                if (runtime.libraryDb->rbUsbExportInProgressAt(mountPath))
                    return QStringLiteral("The RB USB export is still running.");
                QString root = QDir::cleanPath(QFileInfo(mountPath).absoluteFilePath());
                if (!root.endsWith(QLatin1Char('/')))
                    root.append(QLatin1Char('/'));
                const auto onDevice = [&root](const QString& path) {
                    return !path.isEmpty() && QFileInfo(path).absoluteFilePath().startsWith(root,
#ifdef Q_OS_WIN
                        Qt::CaseInsensitive
#else
                        Qt::CaseSensitive
#endif
                    );
                };
                if (runtime.audioEngine && runtime.audioEngine->recorder().recording()
                    && onDevice(runtime.audioEngine->recorder().filePath()))
                    return QStringLiteral("Stop the recording on this device before ejecting.");
                bool ready = true;
                for (auto* deck : {runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()}) {
                    if (!deck || (deck->externalSourceId() != sourceId && !onDevice(deck->trackFilePath())))
                        continue;
                    const auto result = deck->prepareUsbEject(sourceId);
                    if (result && !result->isEmpty())
                        return result;
                    ready &= result.has_value();
                }
                return ready ? std::optional<QString>(QString{}) : std::nullopt;
            });
            const auto applyMonitoring = [&settingsManager, &runtime] {
                AudioEngine::setSplitCue(settingsManager.splitCue());
                AudioEngine::setMasterMono(settingsManager.masterMono());
                runtime.audioEngine->recorder().setDirectory(settingsManager.recordingDirectory());
            };
            applyMonitoring();
            QObject::connect(&settingsManager, &SettingsManager::liveSettingsChanged, &app, applyMonitoring);
            runtime.libraryPreviewPlayer = std::make_unique<LibraryPreviewPlayer>(
                *runtime.controlClock, *runtime.audioPageCache, &app);
            QObject::connect(runtime.deviceLibraryManager.get(),
                             &DeviceLibraryManager::deviceEjectRequested,
                             runtime.libraryPreviewPlayer.get(),
                             [preview = runtime.libraryPreviewPlayer.get()](const QString&) {
                                 preview->stop();
                             });
            QObject::connect(runtime.deviceLibraryManager.get(), &DeviceLibraryManager::deviceRemoved,
                             runtime.libraryPreviewPlayer.get(), &LibraryPreviewPlayer::stop);
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::SetRecorder,
                                                       &runtime.audioEngine->recorder());
            runtime.mixTracklist = std::make_unique<MixTracklistController>(
                runtime.audioEngine->recorder(),
                std::array<DjEngine*, 4> {runtime.deckA.get(), runtime.deckB.get(),
                                          runtime.deckC.get(), runtime.deckD.get()},
                &settingsManager);
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::MixTracklist,
                                                       runtime.mixTracklist.get());
            runtime.sampler = std::make_unique<SamplerController>(runtime.audioEngine->sampler(),
                *runtime.controlClock, settingsManager.getConfigDirectoryPath() + "/Sampler", &app);
            runtime.sampler->attachDecks({runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()},
                                         runtime.syncCoordinator.get(), runtime.linkManager.get());
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::Sampler, runtime.sampler.get());
            runtime.rmx = std::make_unique<RmxController>(runtime.audioEngine->rmx(), &app);
            runtime.rmx->attachDecks({runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()});
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::Rmx, runtime.rmx.get());
            runtime.midiClock = std::make_unique<MidiClockController>(&settingsManager);
            runtime.sampler->attachMidiClock(runtime.midiClock.get());
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::MidiClock, runtime.midiClock.get());
            runtime.stems = std::make_unique<StemsController>(&settingsManager);
            runtime.stems->setLibraryDatabase(runtime.libraryDb.get());
            runtime.libraryAnalysisManager->setStemCacheDirectoryProvider(
                [stems = QPointer(runtime.stems.get())] { return stems ? stems->cacheDir() : QString{}; });
            for (DjEngine* deck : {runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()})
                if (deck) deck->attachStemsController(runtime.stems.get());
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::Stems, runtime.stems.get());
            if (runtime.midiManager) runtime.midiManager->connectSampler(runtime.sampler.get());
            QObject::connect(runtime.parameterStore.get(), &ParameterStore::parameterChanged, &app,
                             [&runtime](const QString& id, float value) {
                if (runtime.sampler) {
                    auto& sampler = *runtime.sampler;
                    if (id == "sampler_gain") { sampler.setMidiGainNormalized(value); return; }
                    if (value >= 0.5f) {
                        if (id == "sampler_stop_all") sampler.stopAll();
                        else if (id == "sampler_cue") sampler.setCue(!sampler.cue());
                        else if (id == "sampler_bank_next") sampler.setBank((sampler.bank() + 1) % 4);
                        else if (id == "sampler_bank_previous") sampler.setBank((sampler.bank() + 3) % 4);
                        else if (id.startsWith("sampler_bank") && id.size() == 13) sampler.setBank(id.back().unicode() - '1');
                        else if (id.startsWith("sampler_pad") && id.size() == 12) sampler.trigger(id.back().unicode() - '1');
                    }
                }
                if (value < 0.5f || !runtime.audioEngine) return;
                auto& recorder = runtime.audioEngine->recorder();
                if (id == "recording_toggle") {
                    recorder.toggleRecording();
                } else if (id == "recording_track_mark") recorder.markTrack();
            });
            runtime.previewRegistration = runtime.audioEngine->registerAuxEndpoint(
                *runtime.libraryPreviewPlayer);
            ApplicationLifecycle::setQmlContextProperty(
                engine, QmlContextProperty::LibraryPreview, runtime.libraryPreviewPlayer.get());
            runtime.mixerControl->setDecks(runtime.deckA.get(), runtime.deckB.get(),
                                           runtime.deckC.get(), runtime.deckD.get());
            runtime.automix = std::make_unique<AutomixController>();
            runtime.automix->attach(runtime.deckA.get(), runtime.deckB.get(), runtime.mixerControl.get(),
                                    runtime.libraryDb.get(), &settingsManager, runtime.deviceLibraryManager.get());
            ApplicationLifecycle::setQmlContextProperty(engine, QmlContextProperty::Automix,
                                                       runtime.automix.get());

            // Register the source player before opening the hardware. In
            // particular, JACK may not fully activate a callback that is added
            // only after the client/device has already been opened. A manual
            // Apply appeared to fix startup because it reopened the device with
            // this callback already registered.
            runtime.audioEngine->registerCallback(runtime.audioDeviceService->manager());

            // SettingsManager owns the preferred configuration.  Do not replace
            // it with a backend fallback (or an unavailable-device default) at
            // startup: AudioDeviceService publishes the active configuration.
            const QString preferredAudioType = settingsManager.getAudioMasterDeviceType();
            const QString preferredAudioOutput = settingsManager.getAudioMasterOutputDevice();
            const bool audioSettingsApplied = startupCloseSmoke
                || runtime.deckA->applyAudioDeviceSettings(
                    preferredAudioType,
                    preferredAudioOutput,
                    settingsManager.getAudioSampleRate(),
                    settingsManager.getAudioBufferSize(),
                    settingsManager.getAudioMasterFirstChannel(),
                    settingsManager.getAudioHeadphonesFirstChannel(),
                    settingsManager.getAudioBoothFirstChannel());

            if (startupCloseSmoke) {
                qInfo() << "[startup-smoke] Audio hardware initialization skipped";
            } else if (audioSettingsApplied
                       && !runtime.audioDeviceService->currentOutputDevice().trimmed().isEmpty()) {
                qDebug() << "[startup] Audio preference restored:"
                         << "preferred=" << preferredAudioType << "/" << preferredAudioOutput
                         << "active=" << runtime.audioDeviceService->currentDeviceType()
                         << "/" << runtime.audioDeviceService->currentOutputDevice();
            } else {
                const QString audioError = runtime.audioDeviceService->lastError().isEmpty()
                    ? QStringLiteral("No audio output device is active.")
                    : runtime.audioDeviceService->lastError();
                if (runtime.rootObjectForStartup)
                    runtime.rootObjectForStartup->setProperty("startupAudioError", audioError);
                qWarning() << "[startup] Audio preference could not be restored:"
                           << preferredAudioType << "/" << preferredAudioOutput
                           << audioError;

                // Some Linux audio backends become enumerable shortly after the
                // GUI is ready. Retry a bounded number of times; never poll or
                // replace the user's preferred device with a fallback.
                for (const int delayMs : {750, 2500}) {
                    QTimer::singleShot(delayMs, &app, [&runtime, &settingsManager, delayMs]() {
                        if (runtime.stopping || !runtime.audioDeviceService || !runtime.deckA
                            || !runtime.audioDeviceService->currentOutputDevice().isEmpty()) {
                            return;
                        }

                        const QString retryType = settingsManager.getAudioMasterDeviceType();
                        const QString retryOutput = settingsManager.getAudioMasterOutputDevice();
                        const bool restored = runtime.audioDeviceService->applySettings(
                            retryType,
                            retryOutput,
                            settingsManager.getAudioSampleRate(),
                            settingsManager.getAudioBufferSize(),
                            settingsManager.getAudioMasterFirstChannel(),
                            settingsManager.getAudioHeadphonesFirstChannel(),
                            settingsManager.getAudioBoothFirstChannel());
                        if (restored && !runtime.audioDeviceService->currentOutputDevice()
                                              .trimmed().isEmpty()) {
                            if (runtime.rootObjectForStartup)
                                runtime.rootObjectForStartup->setProperty("startupAudioError", QString());
                            qDebug() << "[startup] Audio preference restored on retry"
                                     << delayMs << "ms:"
                                     << runtime.audioDeviceService->currentDeviceType()
                                     << "/" << runtime.audioDeviceService->currentOutputDevice();
                        } else {
                            const QString audioError = runtime.audioDeviceService->lastError().isEmpty()
                                ? QStringLiteral("No audio output device is active.")
                                : runtime.audioDeviceService->lastError();
                            if (runtime.rootObjectForStartup)
                                runtime.rootObjectForStartup->setProperty(
                                    "startupAudioError", audioError);
                            qWarning() << "[startup] Audio preference retry failed after"
                                       << delayMs << "ms:"
                                       << audioError;
                        }
                    });
                }
            }

            runtime.controlClock->start();
            qDebug() << "[startup] Audio device setup finished" << startupTimer.elapsed() << "ms";
            if (startupCloseSmoke && !startupEarlyCloseSmoke)
                runtime.appConfig->completeFirstRun(false);
            if (runtime.rootObjectForStartup)
                runtime.rootObjectForStartup->setProperty("startupReady", true);
            if (terminalMode && !startupCloseSmoke && runtime.rootObjectForStartup) {
                runtime.rootObjectForStartup->setProperty("headless", true);
                // The terminal is a performance surface: EQ, filter and effects are live from the start,
                // whatever workspace (library or performance) the window was last left in.
                QMetaObject::invokeMethod(runtime.rootObjectForStartup, "selectWorkspace", Q_ARG(QVariant, QVariant(QStringLiteral("performance"))));
                if (runtime.libraryTableModel)
                    runtime.libraryTableModel->refresh();
                TerminalUiServices services;
                services.decks = {runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()};
                services.parameters = runtime.parameterStore.get();
                services.mixer = runtime.mixerControl.get();
                services.library = runtime.libraryTableModel.get();
                services.fx = runtime.fxManager.get();
                services.sampler = runtime.sampler.get();
                services.settings = runtime.settingsManager;
                services.quit = [&runtime] {
                    QTimer::singleShot(0, QCoreApplication::instance(), [&runtime] {
                        // Qt 6 quit() closes the windows and main.qml answers that with its exit prompt.
                        for (QWindow* window : QGuiApplication::allWindows())
                            window->setProperty("allowDirectClose", true);
                        if (runtime.terminalUi)
                            runtime.terminalUi->stop();
                        if (runtime.exitGate)
                            runtime.exitGate->finalizeExit(false);
                        else
                            QCoreApplication::quit();
                    });
                };
                runtime.terminalUi = std::make_unique<TerminalUi>(std::move(services));
                if (!runtime.terminalUi->start(true)) {
                    runtime.terminalUi.reset();
                    qCritical() << "[tui] Could not take over the terminal";
                    QCoreApplication::exit(2);
                } else if (auto* window = qobject_cast<QWindow*>(runtime.rootObjectForStartup.data())) {
                    window->hide();     // nothing is drawn in a window any more
                }
            }
            if (startupCloseSmoke) {
                startupSmokeReady = true;
                qInfo() << "[startup-smoke] Runtime ready; closing initialized root";
                if (!startupEarlyCloseSmoke) {
                    QTimer::singleShot(0, &app, [&runtime, &app, startupFlx10Smoke] {
                        auto* window = qobject_cast<QWindow*>(
                            runtime.rootObjectForStartup.data());
                        if (!window) {
                            qCritical() << "[startup-smoke] Initialized root is not a window";
                            app.exit(2);
                            return;
                        }
                        const QString capturePath = qEnvironmentVariable("BROCKDJ_APP_CAPTURE_DIR");
                        const auto capture = [window, &capturePath](const QString& name, QWindow* target = nullptr,
                                                                   int settleMs = 140) {
                            if (capturePath.isEmpty())
                                return;
                            QEventLoop frameDelay;
                            QTimer::singleShot(settleMs, &frameDelay, &QEventLoop::quit);
                            frameDelay.exec();
                            auto* quickWindow = qobject_cast<QQuickWindow*>(target ? target : window);
                            const auto path = QDir(capturePath).filePath(name + QStringLiteral(".png"));
                            if (!quickWindow || !quickWindow->grabWindow().save(path))
                                qWarning() << "[startup-smoke] Could not save capture" << path;
                        };
                        if (qEnvironmentVariableIsSet("BROCKDJ_TEST_DUAL_START")) {
                            // Dual-screen mode that was already on when the program started (window 1 is built before the decks are
                            // known to the controller): both windows must get all four beat strips with real decks.
                            QElapsedTimer opening; opening.start();
                            while (!runtime.dualScreen->secondWindow() && opening.elapsed() < 6000)
                                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                            QQuickWindow* second = runtime.dualScreen->secondWindow();
                            if (!second) {
                                std::fprintf(stderr, "[startup-smoke] Dual screen at startup: no second window\n");
                                app.exit(2);
                                return;
                            }
                            QTemporaryDir probeDir;
                            std::vector<float> loop;
                            const auto kick = brockdj::drums::render(0, 0);
                            for (int beat = 0; beat < 8; ++beat) {
                                const std::size_t at = static_cast<std::size_t>(beat * 44100 * 60 / 128);
                                if (loop.size() < at) loop.resize(at, 0.f);
                                loop.insert(loop.end(), kick.begin(), kick.end());
                            }
                            const QString wav = probeDir.filePath(QStringLiteral("probe.wav"));
                            brockdj::drums::writeWav(wav.toStdString(), loop);
                            for (DjEngine* deck : {runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()})
                                deck->loadTrack(wav);
                            { QEventLoop wait; QTimer::singleShot(4000, &wait, &QEventLoop::quit); wait.exec(); }
                            runtime.deckC->makeSyncMaster();
                            runtime.deckA->play();
                            runtime.deckC->play();
                            for (QObject* w : {static_cast<QObject*>(window), static_cast<QObject*>(second)}) {
                                if (!w) continue;
                                QStringList info;
                                for (const QVariant& e : w->property("beatStripModel").toList()) {
                                    const auto m = e.toMap();
                                    info << m.value(QStringLiteral("name")).toString() + (m.value(QStringLiteral("engine")).value<QObject*>() ? "" : "(null)");
                                }
                                if (info.join(',') != QStringLiteral("C,A,B,D") || !w->property("dualScreen").toBool()) {
                                    std::fprintf(stderr, "[startup-smoke] Dual screen at startup: beat strips are %s (expected C,A,B,D with decks)\n",
                                                 qPrintable(info.join(',')));
                                    app.exit(2);
                                    return;
                                }
                            }
                            capture(QStringLiteral("start-dual-1"), nullptr, 800);
                            if (second) capture(QStringLiteral("start-dual-2"), second, 300);
                            window->setProperty("masterViewActive", true);
                            if (second) second->setProperty("masterViewActive", true);
                            capture(QStringLiteral("start-master-1"), nullptr, 500);
                            if (second) capture(QStringLiteral("start-master-2"), second, 300);
                            app.exit(0);
                            return;
                        }
                        const auto selectStartupWorkspace = [window, &runtime](const QString& mode) {
                            runtime.settingsManager->setUiState(QStringLiteral("startupWorkspace"), mode);
                            return QMetaObject::invokeMethod(window, "initializeWorkspace")
                                && !window->property("workspaceChoicePending").toBool()
                                && window->property("workspaceMode").toString() == mode;
                        };
                        auto* chooser = window->findChild<QObject*>(QStringLiteral("workspaceStartupChooser"));
                        auto* libraryHeader = window->findChild<QObject*>(QStringLiteral("libraryWorkspaceHeader"));
                        auto* browser = libraryHeader ? libraryHeader->property("browser").value<QObject*>() : nullptr;
                        const auto verifyLibraryBrowser = [browser] {
                            if (!browser)
                                return false;
                            auto* menu = browser->findChild<QObject*>(QStringLiteral("workspaceTrackContextMenu"));
                            auto* automatic = browser->findChild<QObject*>(QStringLiteral("usbRepairAutomaticMode"));
                            browser->setProperty("ctxTrackId", QStringLiteral("rekordbox:fixture:10"));
                            browser->setProperty("ctxUsbNeedsRepair", true);
                            const bool compact = menu && menu->property("count").toInt() == 3;
                            browser->setProperty("ctxTrackId", QString{});
                            browser->setProperty("ctxUsbNeedsRepair", false);

                            const QVariantList playlists{
                                QVariantMap{{"id", "other"}, {"parentId", ""}, {"sortOrder", 2}, {"name", "Other"}},
                                QVariantMap{{"id", "deep"}, {"parentId", "child"}, {"name", "Deep"}},
                                QVariantMap{{"id", "child"}, {"parentId", "root"}, {"folder", true}, {"name", "Child"}},
                                QVariantMap{{"id", "root"}, {"parentId", ""}, {"sortOrder", 1}, {"folder", true}, {"name", "Root"}}
                            };
                            const QVariantMap expanded{{"root", true}, {"child", true}};
                            QVariant tree;
                            const bool built = QMetaObject::invokeMethod(browser, "buildWorkspaceUsbTree",
                                Q_RETURN_ARG(QVariant, tree), Q_ARG(QVariant, QVariant(playlists)),
                                Q_ARG(QVariant, QVariant(expanded)));
                            const auto entries = tree.toList();
                            const QVariantList favorites{
                                QVariantMap{{"trackId", "first"}, {"title", "First"}, {"filePath", "/fixture/first.mp3"}},
                                QVariantMap{{"trackId", "second"}, {"title", "Second"}, {"filePath", "/fixture/second.mp3"}}
                            };
                            browser->setProperty("activeTab", QStringLiteral("favorites"));
                            browser->setProperty("favoriteTracks", favorites);
                            browser->setProperty("browserCursorActive", true);
                            browser->setProperty("browserCursorIndex", 1);
                            browser->setProperty("activeTrackIndex", 0);
                            browser->setProperty("activeTrackFilePath", QStringLiteral("/fixture/first.mp3"));
                            const auto cursorValue = browser->property("workspaceTrack");
                            const auto cursor = cursorValue.metaType() == QMetaType::fromType<QJSValue>()
                                ? cursorValue.value<QJSValue>().toVariant().toMap() : cursorValue.toMap();
                            browser->setProperty("favoriteTracks", QVariantList{});
                            browser->setProperty("activeTab", QStringLiteral("library"));
                            if (cursor.value("title").toString() != QStringLiteral("Second")
                                || cursor.value("filePath").toString() != QStringLiteral("/fixture/second.mp3")) {
                                std::fprintf(stderr, "[startup-smoke] Inspector did not read the current cursor row\n");
                                return false;
                            }
                            return compact && automatic && automatic->property("checked").toBool()
                                && built && entries.size() == 4
                                && entries.at(0).toMap().value("entry").toMap().value("id").toString() == "root"
                                && entries.at(2).toMap().value("entry").toMap().value("id").toString() == "deep"
                                && entries.at(2).toMap().value("guides").toList().size() == 2;
                        };
                        const auto sourceRailAligned = [window] {
                            const auto* rail = window->findChild<QQuickItem*>(QStringLiteral("librarySourceRail"));
                            const auto* local = window->findChild<QQuickItem*>(QStringLiteral("librarySourceLocal"));
                            const auto* rb = window->findChild<QQuickItem*>(QStringLiteral("libraryRailRbLibrary"));
                            const auto* usb = window->findChild<QQuickItem*>(QStringLiteral("libraryDrivesToggle"));
                            const auto* header = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceSourceButton"));
                            const auto* decks = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceDecks"));
                            const auto side = header ? header->width() : 0;
                            if (!rail || !local || !rb || !usb || !decks || !rail->isVisible() || side <= 0)
                                return false;
                            const auto railOrigin = rail->mapToScene({0, 0});
                            return decks->width() == window->width() && decks->mapToScene({0, 0}).x() == 0
                                && header->mapToScene({0, 0}) == QPointF(0, 0)
                                && rail->width() == side && railOrigin.x() == 0
                                && railOrigin.y() >= decks->mapToScene({0, decks->height()}).y()
                                && local->width() == side && local->height() > 0 && usb->size() == local->size()
                                && local->mapToScene({0, 0}) == railOrigin
                                && rail->isAncestorOf(rb)
                                && (!rb->isVisible() || rb->mapToScene({0, 0}) == railOrigin + QPointF(0, local->height()))
                                && usb->mapToScene({0, 0}) == railOrigin + QPointF(0, rail->height() - usb->height());
                        };
                        QTemporaryDir dropDirectory;
                        const auto deliverLibraryDrop = [&runtime, window, libraryHeader, browser, &capture,
                                                         &sourceRailAligned, &dropDirectory] {
                            auto* target = libraryHeader
                                ? libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryTrackDrop")) : nullptr;
                            const auto* overview = libraryHeader
                                ? libraryHeader->findChild<QObject*>(QStringLiteral("libraryOverviewWaveform")) : nullptr;
                            const auto* scrolling = libraryHeader
                                ? libraryHeader->findChild<QObject*>(QStringLiteral("libraryScrollingWaveform")) : nullptr;
                            if (!target || !overview || !scrolling) {
                                std::fprintf(stderr, "[startup-smoke] Library drop target or waveforms unavailable\n");
                                return false;
                            }
                            QElapsedTimer timer;
                            timer.start();
                            while ((!target->isVisible() || target->width() <= 0 || target->height() <= 0)
                                   && timer.elapsed() < 2500) {
                                QCoreApplication::processEvents();
                                QThread::msleep(2);
                            }
                            if (overview->property("engine").value<QObject*>() != runtime.deckA.get()
                                || scrolling->property("engine").value<QObject*>() != runtime.deckA.get()) {
                                std::fprintf(stderr, "[startup-smoke] Library waveforms did not bind to Deck 1\n");
                                return false;
                            }
                            const QPoint position = target->mapToScene(
                                QPointF(target->width() / 2, target->height() / 2)).toPoint();
                            if (!dropDirectory.isValid())
                                return false;
                            const QString path = dropDirectory.filePath(QStringLiteral("Missing # drag fixture.mp3"));
                            QMimeData data;
                            data.setUrls({QUrl::fromLocalFile(path)});
                            QDragEnterEvent entered(dragEnterPosition(position), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
                            QCoreApplication::sendEvent(window, &entered);
                            if (!entered.isAccepted()) {
                                std::fprintf(stderr, "[startup-smoke] Library drag enter rejected at %d,%d\n",
                                             position.x(), position.y());
                                return false;
                            }
                            QDropEvent dropped(QPointF(position), Qt::CopyAction, &data, Qt::LeftButton, Qt::NoModifier);
                            QCoreApplication::sendEvent(window, &dropped);
                            if (!dropped.isAccepted()) {
                                std::fprintf(stderr, "[startup-smoke] Library drop rejected\n");
                                return false;
                            }
                            timer.restart();
                            while (runtime.deckA->trackLoadError().isEmpty() && timer.elapsed() < 1500) {
                                QCoreApplication::processEvents();
                                QThread::msleep(2);
                            }
                            if (!runtime.deckA->trackLoadError().contains(path)) {
                                std::fprintf(stderr, "[startup-smoke] Dropped path did not reach Deck 1: %s\n",
                                             qPrintable(runtime.deckA->trackLoadError()));
                                return false;
                            }
                            auto* scrub = libraryHeader->findChild<QQuickItem*>(
                                QStringLiteral("libraryScrollingWaveformScrub"));
                            SetRecorder audioFixture;
                            audioFixture.configure(48000);
                            if (!scrub || !audioFixture.startRecording(dropDirectory.path()))
                                return false;
                            juce::AudioBuffer<float> samples(2, 512);
                            for (int block = 0; block < 384; ++block) {
                                for (int frame = 0; frame < 512; ++frame) {
                                    const double time = (block * 512 + frame) / 48000.0;
                                    const double beat = std::fmod(time, 0.46875);
                                    const float sample = static_cast<float>(
                                        0.65 * std::exp(-12.0 * beat) * std::sin(314.159 * time)
                                        + 0.12 * std::sin(2764.60 * time));
                                    samples.setSample(0, frame, sample);
                                    samples.setSample(1, frame, sample);
                                }
                                audioFixture.capture(samples, 512);
                            }
                            audioFixture.stopRecording();
                            runtime.deckA->loadTrack(audioFixture.filePath());
                            timer.restart();
                            while (!runtime.deckA->hasTrack() && timer.elapsed() < 2500) {
                                QCoreApplication::processEvents();
                                QThread::msleep(2);
                            }
                            if (!runtime.deckA->hasTrack() || !scrub->isEnabled())
                                return false;
                            const QPointF grab = scrub->mapToScene({scrub->width() / 2, scrub->height() / 2});
                            const auto sendMouse = [window](QEvent::Type type, QPointF pos, Qt::MouseButton button,
                                                            Qt::MouseButtons buttons) {
                                QMouseEvent mouse(type, pos, window->mapToGlobal(pos), button, buttons, Qt::NoModifier);
                                QCoreApplication::sendEvent(window, &mouse);
                            };
                            sendMouse(QEvent::MouseButtonPress, grab, Qt::LeftButton, Qt::LeftButton);
                            const bool caught = runtime.deckA->isScrubbing();
                            const auto& router = runtime.deckA->audioEndpoint().renderModeRouter();
                            const double atGrab = router.displayPositionSeconds();
                            const QPointF moved = grab - QPointF(22, 0);
                            sendMouse(QEvent::MouseMove, moved, Qt::NoButton, Qt::LeftButton);
                            const bool advanced = router.displayPositionSeconds() > atGrab;
                            sendMouse(QEvent::MouseButtonRelease, moved, Qt::LeftButton, Qt::NoButton);
                            if (!caught || !advanced || runtime.deckA->isScrubbing()) {
                                std::fprintf(stderr, "[startup-smoke] Library waveform did not scrub Deck 1\n");
                                return false;
                            }
                            runtime.deckA->finishScrubWithoutInertia();
                            auto* padRepeater = libraryHeader->findChild<QObject*>(QStringLiteral("libraryHotCuePads"));
                            QQuickItem* firstPad = nullptr;
                            double previousX = -1;
                            for (int index = 0; index < 8; ++index) {
                                QQuickItem* pad = nullptr;
                                if (padRepeater)
                                    QMetaObject::invokeMethod(padRepeater, "itemAt",
                                        Q_RETURN_ARG(QQuickItem*, pad), Q_ARG(int, index));
                                if (!pad || !pad->isEnabled() || pad->width() < 32
                                    || (firstPad && (pad->x() <= previousX || pad->y() != firstPad->y()))) {
                                    std::fprintf(stderr, "[startup-smoke] Library Hot Cue %d did not fit on one row (width %.1f)\n",
                                                 index + 1, pad ? pad->width() : 0.0);
                                    return false;
                                }
                                if (!firstPad)
                                    firstPad = pad;
                                previousX = pad->x();
                            }
                            auto* cue = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceCue"));
                            auto* play = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryWorkspacePlay"));
                            const auto* title = libraryHeader->findChild<QObject*>(QStringLiteral("libraryPlayerTrackTitle"));
                            if (!cue || !cue->isEnabled() || !play || !play->isEnabled() || !title
                                || title->property("text").toString().isEmpty())
                                return false;
                            const auto tap = [&sendMouse](const QQuickItem* target) {
                                const auto center = target->mapToScene({target->width() / 2, target->height() / 2});
                                sendMouse(QEvent::MouseButtonPress, center, Qt::LeftButton, Qt::LeftButton);
                                sendMouse(QEvent::MouseButtonRelease, center, Qt::LeftButton, Qt::NoButton);
                            };
                            const auto* analyze = browser->findChild<QQuickItem*>(QStringLiteral("libraryAnalyzeMissing"));
                            const auto* analyzeOptions = browser->findChild<QQuickItem*>(QStringLiteral("libraryAnalyzeOptions"));
                            auto* analyzeMenu = browser->findChild<QObject*>(QStringLiteral("libraryAnalyzeOptionsMenu"));
                            if (!analyze || !analyzeOptions || !analyzeMenu || !analyze->isVisible()
                                || !analyzeOptions->isVisible()
                                || analyze->mapToScene({analyze->width(), 0}).x() != analyzeOptions->mapToScene({0, 0}).x()) {
                                std::fprintf(stderr, "[startup-smoke] Library analysis split control is unavailable\n");
                                return false;
                            }
                            tap(analyzeOptions);
                            if (!analyzeMenu->property("visible").toBool()) {
                                std::fprintf(stderr, "[startup-smoke] Analysis dropdown did not open\n");
                                return false;
                            }
                            QMetaObject::invokeMethod(analyzeMenu, "close");
                            auto* analysisProgress = browser->findChild<QQuickItem*>(QStringLiteral("libraryAnalyzeProgressTrack"));
                            const auto* divider = browser->findChild<QQuickItem*>(QStringLiteral("libraryAnalyzeDivider"));
                            const QString previewId = QStringLiteral("startup-preview-fixture");
                            const QString previewPath = dropDirectory.filePath(QStringLiteral("Preview fixture.wav"));
                            if (!runtime.libraryDb->addTrack(previewId, QStringLiteral("Preview fixture"), {}, 120, previewPath)
                                || !runtime.libraryDb->upsertMainCuePoint(previewId, 30.0))
                                return false;
                            runtime.libraryAnalysisManager->analyzeTrack(previewId, audioFixture.filePath(), {});
                            const bool progressSpansDropdown = analysisProgress && divider
                                && analysisProgress->isVisible() && !analyzeOptions->isEnabled()
                                && !analyzeOptions->property("background").value<QObject*>()
                                && analysisProgress->x() + analysisProgress->width()
                                    == analyzeOptions->x() + analyzeOptions->width() - 1
                                && divider->y() + divider->height() == analysisProgress->y();
                            runtime.libraryAnalysisManager->cancel();
                            if (!progressSpansDropdown) {
                                std::fprintf(stderr, "[startup-smoke] Analysis progress did not span both segments\n");
                                return false;
                            }
                            const auto findItem = [](auto&& self, QQuickItem* parent, const QString& name) -> QQuickItem* {
                                if (parent->isVisible() && parent->objectName() == name)
                                    return parent;
                                for (auto* child : parent->childItems())
                                    if (auto* match = self(self, child, name))
                                        return match;
                                return nullptr;
                            };
                            const auto findPreview = [&](auto&& self, QQuickItem* parent) -> QQuickItem* {
                                if (parent->isVisible() && parent->objectName() == QStringLiteral("libraryTrackPreview")
                                    && parent->property("trackPath").toString() == previewPath)
                                    return parent;
                                for (auto* child : parent->childItems())
                                    if (auto* match = self(self, child))
                                        return match;
                                return nullptr;
                            };
                            auto* quickBrowser = qobject_cast<QQuickItem*>(browser);
                            QQuickItem* preview = nullptr;
                            timer.restart();
                            while (quickBrowser && !preview && timer.elapsed() < 1500) {
                                QCoreApplication::processEvents();
                                preview = findPreview(findPreview, quickBrowser);
                                QThread::msleep(2);
                            }
                            const auto markerName = QStringLiteral("libraryPreviewCue");
                            auto* marker = preview ? findItem(findItem, preview, markerName) : nullptr;
                            const auto atFraction = [](const QQuickItem* item, double fraction) {
                                return item && std::abs(item->x() - fraction * item->parentItem()->width()) < .5;
                            };
                            if (!atFraction(marker, .25)
                                || !runtime.libraryDb->upsertMainCuePoint(previewId, 90.0)
                                || !atFraction(findItem(findItem, preview, markerName), .75)
                                || !runtime.libraryDb->upsertMainCuePoint(previewId, -1.0)
                                || findItem(findItem, preview, markerName)) {
                                std::fprintf(stderr, "[startup-smoke] Waveform thumbnail did not update its cue position\n");
                                return false;
                            }
                            const QSizeF compactPreviewSize = preview->size();
                            window->setProperty("libraryBrowserExpanded", true);
                            QCoreApplication::processEvents();
                            preview = findPreview(findPreview, quickBrowser);
                            const bool expandedPreview = preview
                                && preview->width() >= compactPreviewSize.width() + 70
                                && preview->height() > compactPreviewSize.height();
                            window->setProperty("libraryBrowserExpanded", false);
                            runtime.libraryDb->removeTrackFromLibrary(previewId);
                            QCoreApplication::processEvents();
                            if (!expandedPreview) {
                                std::fprintf(stderr, "[startup-smoke] Big Mode did not enlarge the waveform thumbnail\n");
                                return false;
                            }
                            tap(cue);
                            tap(firstPad);
                            if (runtime.deckA->mainCueSec() < 0.0
                                || !runtime.deckA->hotCues().value(0).toMap().value("set").toBool()) {
                                std::fprintf(stderr, "[startup-smoke] Library CUE and Hot Cue did not reach Deck 1\n");
                                return false;
                            }
                            auto* loopTab = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryPreparationTab1"));
                            auto* gridTab = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryPreparationTab2"));
                            auto* status = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceStatus"));
                            if (!loopTab || !gridTab || !status || !status->isVisible()) {
                                std::fprintf(stderr, "[startup-smoke] Library preparation tabs or status are missing\n");
                                return false;
                            }
                            tap(loopTab);
                            if (libraryHeader->property("preparationPage").toInt() != 1 || firstPad->isVisible()) {
                                std::fprintf(stderr, "[startup-smoke] Library Loop tab did not open\n");
                                return false;
                            }
                            tap(gridTab);
                            auto* lock = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryGridLock"));
                            if (libraryHeader->property("preparationPage").toInt() != 2 || !lock || !lock->isVisible()) {
                                std::fprintf(stderr, "[startup-smoke] Library Beatgrid tab did not open\n");
                                return false;
                            }
                            auto* hotCueTab = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryPreparationTab0"));
                            if (!hotCueTab)
                                return false;
                            tap(hotCueTab);
                            if (!firstPad->isVisible())
                                return false;

                            auto* parts = libraryHeader->findChild<QQuickItem*>(QStringLiteral("librarySongParts"));
                            const auto* player = qobject_cast<QQuickItem*>(libraryHeader);
                            if (!parts || !player || !parts->isVisible() || parts->height() <= 0)
                                return false;
                            const auto playerSize = player->size();
                            const auto partsPosition = parts->mapToScene({0, 0});
                            runtime.deckA->getTrackData()->setSegmentsData({
                                {QStringLiteral("Intro"), 0.0f, 0.3f, QStringLiteral("#167da5"), 0.0f},
                                {QStringLiteral("Drop"), 0.3f, 0.6f, QStringLiteral("#a54b16"), 0.0f}
                            });
                            QCoreApplication::processEvents();
                            if (!parts->isVisible() || parts->width() <= 0.0 || player->size() != playerSize
                                || parts->mapToScene({0, 0}) != partsPosition || parts->childItems().size() < 2) {
                                std::fprintf(stderr, "[startup-smoke] Library song parts did not appear in the reserved row\n");
                                return false;
                            }

                            tap(play);
                            if (!runtime.deckA->isPlaying()) {
                                std::fprintf(stderr, "[startup-smoke] Library Play did not start Deck 1\n");
                                return false;
                            }
                            tap(play);
                            if (runtime.deckA->isPlaying())
                                return false;
                            if (!sourceRailAligned()) {
                                std::fprintf(stderr, "[startup-smoke] Library source rail does not align with the header tile\n");
                                return false;
                            }
                            const auto* sidebar = browser->findChild<QQuickItem*>(QStringLiteral("workspaceCollectionSidebar"));
                            const auto* externalSidebar = browser->findChild<QQuickItem*>(QStringLiteral("workspaceExternalSidebar"));
                            if (!sidebar || !sidebar->isVisible() || !externalSidebar
                                || browser->findChild<QQuickItem*>(QStringLiteral("workspaceLibraryTabs"))) {
                                qCritical() << "[startup-smoke] Library browser must not duplicate the rail's Local and RB tiles";
                                return false;
                            }
                            const auto* rail = browser->findChild<QQuickItem*>(QStringLiteral("librarySourceRail"));
                            const auto* localTile = rail ? rail->findChild<QQuickItem*>(QStringLiteral("librarySourceLocal")) : nullptr;
                            if (!localTile)
                                return false;
                            const auto* drives = rail->findChild<QQuickItem*>(QStringLiteral("libraryDrivesToggle"));
                            auto* column = browser->findChild<QQuickItem*>(QStringLiteral("workspaceDrives"));
                            if (!drives || !column || column->isVisible())
                                return false;
                            tap(drives);
                            if (!column->isVisible() || !sidebar->isVisible())
                                return false;
                            QTemporaryDir engineVolume;
                            if (!engineVolume.isValid())
                                return false;
                            brockdj::library::RekordboxXmlLibrary fixture;
                            brockdj::library::RekordboxXmlTrack track;
                            track.path = audioFixture.filePath();
                            track.title = QStringLiteral("Drive preview");
                            fixture.tracks.append(track);
                            brockdj::library::RekordboxXmlNode list;
                            list.name = QStringLiteral("Prepare");
                            fixture.playlists.append(list);
                            auto secondSong = track;
                            secondSong.path = dropDirectory.filePath("different.wav");
                            secondSong.title = QStringLiteral("Second track");
                            QFile different(secondSong.path);
                            if (!QFile::copy(track.path, secondSong.path) || !different.open(QIODevice::ReadWrite)
                                || !different.seek(different.size() - 20) || different.write("test", 4) != 4)
                                return false;
                            different.close();
                            QTemporaryDir rbVolume;
                            if (!rbVolume.isValid())
                                return false;
                            for (bool engine : {true, false}) {
                                if (!engine && !runtime.libraryDb->rbUsbExportAvailable())
                                    continue;
                                const auto root = engine ? engineVolume.path() : rbVolume.path();
                                auto apply = [&](const auto& data, bool update) {
                                    const auto message = brockdj::library::stageAndPublishUsb(root, data, engine, update,
                                        [](const QString&) { return QString{}; });
                                    if (!message.isEmpty())
                                        qCritical() << "[startup-smoke] USB export" << engine << message;
                                    return message.isEmpty();
                                };
                                if (!apply(brockdj::library::RekordboxXmlLibrary{}, false) || !apply(fixture, true))
                                    return false;
                                auto extra = fixture;
                                extra.playlists.first().name = QStringLiteral("Late set");
                                extra.tracks.append(secondSong);
                                auto revised = fixture;
                                revised.tracks.first() = secondSong;
                                if (!apply(extra, true) || !apply(revised, true) || !apply(revised, true))
                                    return false;
                            }
                            auto* devices = runtime.deviceLibraryManager.get();
                            devices->inspectTestSystemDevices({
                                QVariantMap{{"device", "engine-smoke"}, {"name", "Club Set"},
                                            {"mountPath", engineVolume.path()}, {"fileSystemType", "exFAT"}},
                                QVariantMap{{"device", "empty-smoke"}, {"name", "Backup"},
                                            {"mountPath", dropDirectory.path()}, {"fileSystemType", "FAT32"}}});
                            timer.restart();
                            QQuickItem* drive = nullptr;
                            do {
                                QCoreApplication::processEvents();
                                drive = findItem(findItem, column, QStringLiteral("driveRow_engineDj"));
                                QThread::msleep(2);
                            } while ((devices->busy() || !drive) && timer.elapsed() < 2500);
                            if (!drive || !findItem(findItem, column, QStringLiteral("driveRow_genericUsb")))
                                return false;
                            tap(drive);
                            if (!findItem(findItem, column, QStringLiteral("driveBrowseLibrary")))
                                return false;
                            capture(QStringLiteral("library-drives"));
                            const auto* driveWidthHandle = findItem(findItem, column, QStringLiteral("drivesResize"));
                            if (!driveWidthHandle)
                                return false;
                            const auto handlePos = driveWidthHandle->mapToScene({3, driveWidthHandle->height() / 2});
                            const auto resized = handlePos + QPointF(34, 0);
                            const auto oldWidth = column->width();
                            sendMouse(QEvent::MouseButtonPress, handlePos, Qt::LeftButton, Qt::LeftButton);
                            sendMouse(QEvent::MouseMove, resized, Qt::NoButton, Qt::LeftButton);
                            sendMouse(QEvent::MouseButtonRelease, resized, Qt::LeftButton, Qt::NoButton);
                            QCoreApplication::processEvents();
                            if (browser->property("drivesWidth").toInt() <= oldWidth)
                                return false;
                            auto* driveList = findItem(findItem, column, QStringLiteral("drivePlaylist"));
                            if (!driveList)
                                return false;
                            tap(driveList);
                            QCoreApplication::processEvents();
                            if (browser->property("usbBrowseMode").toString() != "playlistTracks" || devices->trackCount() != 1)
                                return false;
                            capture(QStringLiteral("library-drive-playlist"));
                            auto* allSongs = findItem(findItem, column, QStringLiteral("driveBrowseLibrary"));
                            if (!allSongs)
                                return false;
                            tap(allSongs);
                            if (devices->trackCount() != 2)
                                return false;
                            tap(localTile);
                            drive = findItem(findItem, column, QStringLiteral("driveRow_engineDj"));
                            if (!drive)
                                return false;
                            tap(drive);
                            auto* blank = findItem(findItem, column, QStringLiteral("driveRow_genericUsb"));
                            if (!blank)
                                return false;
                            QCoreApplication::processEvents();
                            tap(blank);
                            QCoreApplication::processEvents();
                            if (!findItem(findItem, column, QStringLiteral("driveCreateLibrary")))
                                return false;
                            capture(QStringLiteral("library-drive-empty"));
                            devices->inspectTestSystemDevices({});
                            tap(drives);
                            if (column->isVisible())
                                return false;
                            browser->setProperty("searchText", QStringLiteral("Deck"));
                            for (const auto& entry : {std::pair{"libraryRailFiles", "files"},
                                                     std::pair{"libraryRailStreaming", "streaming"},
                                                     std::pair{"libraryRailHealth", "health"}}) {
                                const auto* item = rail->findChild<QQuickItem*>(QString::fromLatin1(entry.first));
                                if (!item || !item->isVisible() || !rail->isAncestorOf(item))
                                    return false;
                                tap(item);
                                if (browser->property("activeTab").toString() != QString::fromLatin1(entry.second)
                                    || !item->property("checked").toBool() || localTile->property("checked").toBool()
                                    || sidebar->isVisible())
                                    return false;
                            }
                            tap(localTile);
                            if (browser->property("activeTab").toString() != QStringLiteral("library")
                                || browser->property("searchText").toString() != QStringLiteral("Deck") || !sidebar->isVisible())
                                return false;
                            browser->setProperty("searchText", QString{});
                            // The compact deck layout has a fixed-height overview without a resize handle.
                            if (!overview->property("rectified").toBool() || overview->property("renderStyle").toInt() != 0) {
                                std::fprintf(stderr, "[startup-smoke] Library overview is missing its RGB skyline\n");
                                return false;
                            }

                            if (!QMetaObject::invokeMethod(browser, "resetColumns"))
                                return false;
                            QCoreApplication::processEvents();
                            const auto headers = browser->findChildren<QQuickItem*>(QStringLiteral("libraryVisibleColumnHeaders"));
                            auto* visibleHeaders = [&headers]() -> QQuickItem* {
                                for (auto* repeater : headers) {
                                    if (repeater->isVisible())
                                        return repeater;
                                }
                                return nullptr;
                            }();
                            QQuickItem* titleColumn = nullptr;
                            QQuickItem* artistColumn = nullptr;
                            if (visibleHeaders) {
                                QMetaObject::invokeMethod(visibleHeaders, "itemAt", Q_RETURN_ARG(QQuickItem*, titleColumn), Q_ARG(int, 1));
                                QMetaObject::invokeMethod(visibleHeaders, "itemAt", Q_RETURN_ARG(QQuickItem*, artistColumn), Q_ARG(int, 2));
                            }
                            if (!titleColumn || !artistColumn)
                                return false;
                            const QPointF from = titleColumn->mapToScene({titleColumn->width() / 2, titleColumn->height() / 2});
                            const QPointF to = artistColumn->mapToScene({artistColumn->width() / 2, artistColumn->height() / 2});
                            sendMouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
                            sendMouse(QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
                            sendMouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
                            sendMouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
                            QCoreApplication::processEvents();
                            const auto columnOrder = browser->property("columnOrder").value<QJSValue>().toVariant().toList();
                            if (columnOrder.value(2).toString() != QStringLiteral("title")) {
                                qWarning() << "[startup-smoke] Library column drag did not change the order"
                                           << from << to << columnOrder;
                                return false;
                            }

                            // Exercise the same metadata notification and touch path as a
                            // completed analysis. Only the startup fixture is modified.
                            auto* keyButton = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryTrackKey"));
                            auto* keyMap = libraryHeader->findChild<QObject*>(QStringLiteral("libraryHarmonyMap"));
                            if (!keyButton || !keyMap) return false;
                            const QVariantMap cMajor{{"root", 0}, {"minor", false}};
                            const QVariantMap aMinor{{"root", 9}, {"minor", true}};
                            const QVariantList regions{
                                QVariantMap{{"start", 0.}, {"end", 1.}, {"root", 0}, {"minor", false}, {"alternative", aMinor}},
                                QVariantMap{{"start", 1.5}, {"end", 2.}, {"root", 9}, {"minor", true}, {"alternative", cMajor}}};
                            runtime.deckA->getTrackData()->setKeyData("8B",
                                {{"source", "fixture"}, {"winner", cMajor}, {"alternative", aMinor}, {"regions", regions}});
                            QCoreApplication::processEvents();
                            tap(keyButton);
                            if (!keyMap->property("visible").toBool() || keyMap->property("regionCount").toInt() != 2) {
                                qWarning() << "[startup-smoke] Prepare harmonic region map did not open";
                                return false;
                            }
                            capture(QStringLiteral("library-harmony-map"));
                            QMetaObject::invokeMethod(keyMap, "close");
                            QCoreApplication::processEvents();

                            if (auto* smartDialog = window->findChild<QObject*>(QStringLiteral("smartPlaylistDialog"))) {
                                QMetaObject::invokeMethod(smartDialog, "open");
                                QCoreApplication::processEvents();
                                if (!smartDialog->property("visible").toBool()) {
                                    std::fprintf(stderr, "[startup-smoke] Smart playlist dialog did not open\n");
                                    return false;
                                }
                                capture(QStringLiteral("library-smart-playlist-dialog"));
                                QMetaObject::invokeMethod(smartDialog, "close");
                                QCoreApplication::processEvents();
                            }

                            auto* bpmButton = libraryHeader->findChild<QQuickItem*>(QStringLiteral("libraryTrackBpm"));
                            auto* editor = libraryHeader->findChild<QObject*>(QStringLiteral("libraryBpmEditor"));
                            if (!bpmButton || !editor)
                                return false;
                            tap(bpmButton);
                            auto* field = editor->findChild<QQuickItem*>(QStringLiteral("libraryBpmField"));
                            if (!editor->property("visible").toBool() || !field) {
                                std::fprintf(stderr, "[startup-smoke] Library BPM editor did not open\n");
                                return false;
                            }
                            capture(QStringLiteral("library-bpm-editor"));
                            field->setProperty("text", QStringLiteral("128"));
                            if (!QMetaObject::invokeMethod(editor, "apply")
                                || std::abs(runtime.deckA->getTrackData()->getBpm() - 128.0) > 0.01) {
                                std::fprintf(stderr, "[startup-smoke] Library BPM edit did not update Deck 1\n");
                                return false;
                            }
                            auto* memory = libraryHeader->findChild<QQuickItem*>(QStringLiteral("prepareStoreMemory"));
                            auto* time = libraryHeader->findChild<QQuickItem*>(QStringLiteral("prepareTime"));
                            if (!memory || !time || !memory->isVisible() || !time->isVisible())
                                return false;
                            tap(time);
                            if (!libraryHeader->property("remainingTime").toBool())
                                return false;
                            tap(time);
                            const auto cueCount = runtime.deckA->memoryCues().size();
                            tap(memory);
                            if (runtime.deckA->memoryCues().size() != cueCount + 1) {
                                qWarning() << "[startup-smoke] Prepare did not store the memory cue";
                                return false;
                            }
                            tap(loopTab);
                            auto* length = libraryHeader->findChild<QQuickItem*>(QStringLiteral("prepareLoopLength"));
                            auto* beatLoop = libraryHeader->findChild<QQuickItem*>(QStringLiteral("prepareBeatLoop"));
                            if (!length || !beatLoop || !length->isVisible()
                                || !QMetaObject::invokeMethod(length, "activated", Q_ARG(int, 3))
                                || libraryHeader->property("loopBeats").toDouble() != 2.0)
                                return false;
                            if (!beatLoop->isEnabled() || !beatLoop->isVisible()) {
                                qWarning() << "[startup-smoke] Manual BPM did not enable the Prepare loop controls";
                                return false;
                            }
                            tap(beatLoop);
                            if (!runtime.deckA->loopActive() || std::abs(runtime.deckA->loopLengthBeats() - 2.0) > 0.01)
                                return false;
                            capture(QStringLiteral("library-loop-tools"));
                            tap(beatLoop);
                            if (runtime.deckA->loopActive())
                                return false;
                            tap(gridTab);
                            capture(QStringLiteral("library-grid-tools"));
                            tap(hotCueTab);
                            WaveformCache::Payload previewCache;
                            previewCache.pointsPerSecond = DjEngine::WAVEFORM_POINTS_PER_SECOND;
                            previewCache.spectralPointsPerSecond = previewCache.pointsPerSecond;
                            previewCache.totalExpected = 64;
                            previewCache.waveform.fill({-0.8f, 0.8f, 0.8f, 0.5f}, 64);
                            previewCache.spectral.fill({0.8f, 0.5f, 1.0f, 0.0f, 0.0f}, 32);
                            previewCache.spectral.append(QVector<TrackData::SpectralWaveformPoint>(
                                32, {0.8f, 0.5f, 0.0f, 0.0f, 1.0f}));
                            previewCache.overview = previewCache.spectral;
                            if (!WaveformCache::saveForFile(audioFixture.filePath(), previewCache))
                                return false;
                            const std::unique_ptr<QQuickImageProvider> provider(
                                LibraryPreviewPlayer::createWaveformImageProvider());
                            const auto image = provider->requestImage(
                                QString::fromUtf8(QUrl::toPercentEncoding(audioFixture.filePath())) + "/1",
                                nullptr, {384, 0});
                            if (image.size() != QSize(384, 32)) {
                                std::fprintf(stderr, "[startup-smoke] Mini-waveform did not load the cached audio\n");
                                return false;
                            }
                            const auto bass = image.pixelColor(40, 30);
                            const auto treble = image.pixelColor(344, 30);
                            if (bass.red() <= bass.blue() || treble.blue() <= treble.red()
                                || image.pixelColor(40, 0).alpha() != 0) {
                                std::fprintf(stderr, "[startup-smoke] Mini-waveform did not render a coloured skyline\n");
                                return false;
                            }
                            capture(QStringLiteral("library-preparation"));
                            auto* networkPage = window->findChild<QObject*>(QStringLiteral("djNetworkPage"));
                            if (!networkPage || !QMetaObject::invokeMethod(window, "openDjNetwork"))
                                return false;
                            capture(QStringLiteral("library-dj-link"));
                            if (!networkPage->property("visible").toBool()
                                || !QMetaObject::invokeMethod(window, "requestAppClose")
                                || networkPage->property("visible").toBool()
                                || !window->property("exitPromptVisible").toBool())
                                return false;
                            capture(QStringLiteral("exit-from-link"));
                            if (!QMetaObject::invokeMethod(window, "cancelAppClosePrompt")
                                || !networkPage->property("visible").toBool() || !QMetaObject::invokeMethod(networkPage, "close"))
                                return false;

                            auto* workspaceDecks = window->findChild<QObject*>(QStringLiteral("libraryWorkspaceDecks"));
                            const auto requestLayout = [workspaceDecks](bool dual) {
                                return workspaceDecks && QMetaObject::invokeMethod(workspaceDecks, "requestLayout",
                                    Q_ARG(QVariant, QVariant(dual)));
                            };
                            auto* route = window->findChild<QObject*>(QStringLiteral("libraryRouteDialog"));
                            const auto prepRoute = [window] { return window->property("libraryPreparationRoute").toBool(); };
                            if (!route || !prepRoute() || !requestLayout(true) || !route->property("visible").toBool()
                                || !prepRoute() || !QMetaObject::invokeMethod(route, "reject")
                                || !prepRoute() || !requestLayout(true) || !QMetaObject::invokeMethod(route, "accept")
                                || prepRoute())
                                return false;
                            const auto oldSize = window->size();
                            window->resize(1920, 1080);
                            capture(QStringLiteral("library-dual-empty-b-1920x1080"));
                            const auto secondPath = dropDirectory.filePath(QStringLiteral("Deck B.wav"));
                            if (!QFile::copy(audioFixture.filePath(), secondPath))
                                return false;
                            const auto* secondHeader = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceDeckB"));
                            const auto* secondDrop = secondHeader
                                ? secondHeader->findChild<QQuickItem*>(QStringLiteral("libraryTrackDrop")) : nullptr;
                            QCoreApplication::processEvents();
                            if (!secondDrop || !secondDrop->isVisible() || secondDrop->width() <= 0 || secondDrop->height() <= 0)
                                return false;
                            const auto secondPosition = secondDrop->mapToScene(
                                {secondDrop->width() / 2, secondDrop->height() / 2}).toPoint();
                            QMimeData secondData;
                            secondData.setUrls({QUrl::fromLocalFile(secondPath)});
                            QDragEnterEvent enterB(dragEnterPosition(secondPosition), Qt::CopyAction, &secondData, Qt::LeftButton, Qt::NoModifier);
                            QCoreApplication::sendEvent(window, &enterB);
                            QDropEvent dropB(QPointF(secondPosition), Qt::CopyAction, &secondData, Qt::LeftButton, Qt::NoModifier);
                            QCoreApplication::sendEvent(window, &dropB);
                            if (!enterB.isAccepted() || !dropB.isAccepted()) {
                                std::fprintf(stderr, "[startup-smoke] Dual Deck B drag and drop was rejected\n");
                                return false;
                            }
                            timer.restart();
                            while (!runtime.deckB->hasTrack() && timer.elapsed() < 2500) {
                                QCoreApplication::processEvents();
                                QThread::msleep(2);
                            }
                            if (!runtime.deckB->hasTrack() || runtime.deckB->trackFilePath() != secondPath
                                || runtime.deckA->trackFilePath() != audioFixture.filePath()) {
                                std::fprintf(stderr, "[startup-smoke] Deck B did not load: %s\n",
                                             qPrintable(runtime.deckB->trackLoadError()));
                                return false;
                            }
                            runtime.deckB->storeHotCue(0);
                            runtime.deckB->editCuePad(0, QStringLiteral("First beat"), QStringLiteral("#72baff"));
                            QCoreApplication::processEvents();
                            auto* second = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceDeckB"));
                            const auto item = [](QObject* parent, const char* name) {
                                return parent ? parent->findChild<QQuickItem*>(QString::fromLatin1(name)) : nullptr;
                            };
                            const auto scenePos = [](const QQuickItem* target) { return target->mapToScene({0, 0}); };
                            auto* waveA = item(libraryHeader, "libraryScrollingWaveform");
                            auto* waveB = item(second, "libraryScrollingWaveform");
                            auto* overviewA = item(libraryHeader, "libraryOverviewWaveform");
                            auto* overviewB = item(second, "libraryOverviewWaveform");
                            auto* padBankB = second ? second->findChild<QObject*>(QStringLiteral("libraryHotCuePads")) : nullptr;
                            QQuickItem* padB = nullptr;
                            if (padBankB)
                                QMetaObject::invokeMethod(padBankB, "itemAt", Q_RETURN_ARG(QQuickItem*, padB), Q_ARG(int, 0));
                            const auto* syncB = item(second, "libraryDeckSync");
                            const auto* quantizeB = item(second, "libraryDeckQuantize");
                            if (!waveA || !waveB || !overviewA || !overviewB || !padB
                                || !waveA->property("numberedCues").toBool() || !waveB->property("numberedCues").toBool()
                                || !overviewA->property("numberedCues").toBool() || !overviewB->property("numberedCues").toBool()
                                || !padB->property("populated").toBool()
                                || padB->property("cueLabel").toString() != QStringLiteral("First beat")
                                || padB->property("accentColor").value<QColor>() != QColor(QStringLiteral("#72baff"))
                                || !syncB || !quantizeB || scenePos(syncB).y() + syncB->height() > scenePos(quantizeB).y()
                                || std::abs(scenePos(waveA).x() - scenePos(waveB).x()) > 1.0
                                || std::abs(waveA->width() - waveB->width()) > 1.0
                                || !(scenePos(overviewA).y() < scenePos(waveA).y()
                                    && scenePos(waveA).y() < scenePos(waveB).y()
                                    && scenePos(waveB).y() < scenePos(overviewB).y()
                                    && scenePos(overviewB).y() < scenePos(padB).y())) {
                                std::fprintf(stderr, "[startup-smoke] Dual waveforms are not mirrored or pads did not update\n");
                                return false;
                            }
                            const auto* gridTabB = item(second, "libraryPreparationTab2");
                            const auto* cuesTabB = item(second, "libraryPreparationTab0");
                            if (!gridTabB || !cuesTabB || !gridTabB->isVisible() || !cuesTabB->isVisible())
                                return false;
                            const auto deckAPage = libraryHeader->property("preparationPage");
                            tap(gridTabB);
                            if (second->property("preparationPage").toInt() != 2
                                || libraryHeader->property("preparationPage") != deckAPage) {
                                qWarning() << "[startup-smoke] Dual Deck editor tabs must switch only their own deck";
                                return false;
                            }
                            tap(cuesTabB);
                            if (second->property("preparationPage").toInt() != 0)
                                return false;
                            for (const auto& size : {QSize(1920, 1080), QSize(1280, 720), QSize(1440, 900),
                                                     QSize(2560, 1440), QSize(2560, 1080)}) {
                                window->resize(size);
                                capture(QStringLiteral("library-dual-%1x%2").arg(size.width()).arg(size.height()));
                            }
                            runtime.deckB->play();
                            const bool wasPlaying = runtime.deckB->isPlaying();
                            const auto cursorBeforeExpand = browser->property("browserCursorIndex");
                            const auto columnsBeforeExpand = browser->property("columnOrder").value<QJSValue>().toVariant();
                            window->setProperty("libraryBrowserExpanded", true);
                            QCoreApplication::processEvents();
                            QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                            const auto* expandedB = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceDeckB"));
                            if (!wasPlaying || prepRoute() || !runtime.deckB->isPlaying() || waveA->isVisible()
                                || browser->property("browserCursorIndex") != cursorBeforeExpand
                                || browser->property("columnOrder").value<QJSValue>().toVariant() != columnsBeforeExpand
                                || (expandedB && expandedB->isVisible())) {
                                std::fprintf(stderr, "[startup-smoke] Expand did not preserve Dual playback or hide decks (started=%d, playing=%d, A visible=%d, B visible=%d)\n",
                                             wasPlaying, runtime.deckB->isPlaying(), waveA->isVisible(),
                                             expandedB && expandedB->isVisible());
                                return false;
                            }
                            window->resize(1920, 1080);
                            capture(QStringLiteral("library-expanded-1920x1080"));
                            if (!requestLayout(true) || prepRoute() || window->property("libraryBrowserExpanded").toBool()
                                || !requestLayout(false) || !QMetaObject::invokeMethod(route, "accept") || !prepRoute())
                                return false;
                            runtime.deckB->pause();
                            runtime.deckB->ejectTrack();
                            const auto regularPlaylist = runtime.libraryDb->createPlaylist(QStringLiteral("Warm-up"));
                            const auto smartPlaylist = runtime.libraryDb->createSmartCollection(
                                QStringLiteral("High energy"), QStringLiteral("[]"));
                            if (regularPlaylist.isEmpty() || smartPlaylist.isEmpty()
                                || !QMetaObject::invokeMethod(browser, "loadPlaylists")
                                || !QMetaObject::invokeMethod(browser, "loadSmartCollections"))
                                return false;
                            QCoreApplication::processEvents();
                            const auto* playlistHeading = sidebar->findChild<QQuickItem*>(QStringLiteral("libraryPlaylistHeading"));
                            if (!playlistHeading)
                                return false;
                            const auto playlistSiblings = playlistHeading->parentItem()->childItems();
                            const auto regular = std::find_if(playlistSiblings.cbegin(), playlistSiblings.cend(), [](const auto* item) {
                                return item->objectName() == QStringLiteral("libraryPlaylistRow");
                            });
                            const auto smart = std::find_if(playlistSiblings.cbegin(), playlistSiblings.cend(), [](const auto* item) {
                                return item->objectName() == QStringLiteral("librarySmartPlaylistRow");
                            });
                            const auto* regularIcon = regular != playlistSiblings.cend()
                                ? (*regular)->template findChild<QQuickItem*>(QStringLiteral("libraryRegularPlaylistIcon")) : nullptr;
                            if (!regularIcon || smart == playlistSiblings.cend()
                                || regularIcon->property("kind").toString() != QStringLiteral("playlist")
                                || (*smart)->property("vectorIcon").toString() != QStringLiteral("smartPlaylist")
                                || (*regular)->y() <= playlistHeading->y() || (*smart)->y() <= playlistHeading->y()) {
                                qCritical() << "[startup-smoke] Regular and smart playlists do not share a heading with distinct icons";
                                return false;
                            }
                            for (const auto& size : {QSize(1280, 720), QSize(1440, 900), QSize(1920, 1080), QSize(2560, 1440)}) {
                                window->resize(size);
                                capture(QStringLiteral("library-single-%1x%2").arg(size.width()).arg(size.height()));
                            }
                            const auto* sourceButton = window->findChild<QQuickItem*>(QStringLiteral("libraryWorkspaceSourceButton"));
                            if (!sourceButton)
                                return false;
                            // The corner tile is a static indicator; the page opens from the rail.
                            tap(sourceButton);
                            QCoreApplication::processEvents();
                            if (window->property("sourcePageActive").toBool())
                                return false;
                            QMetaObject::invokeMethod(window, "openLibrarySourceView");
                            QCoreApplication::processEvents();
                            if (!window->property("sourcePageActive").toBool() || !prepRoute())
                                return false;
                            capture(QStringLiteral("library-source-selection"));
                            QMetaObject::invokeMethod(window, "toggleLibrarySourceView");
                            QCoreApplication::processEvents();
                            if (window->property("sourcePageActive").toBool())
                                return false;
                            window->resize(oldSize);
                            return true;
                        };
                        runtime.settingsManager->setUiState(QStringLiteral("startupWorkspace"), QStringLiteral("ask"));
                        QMetaObject::invokeMethod(window, "initializeWorkspace");
                        if (!window->property("workspaceChoicePending").toBool()
                            || !chooser || !QMetaObject::invokeMethod(chooser, "workspaceSelected",
                                                                     Q_ARG(QString, QStringLiteral("library")))
                            || window->property("workspaceMode").toString() != QStringLiteral("library")
                            || !verifyLibraryBrowser()
                            || !selectStartupWorkspace(QStringLiteral("library"))
                            || !libraryHeader || libraryHeader->property("deck").value<QObject*>() != runtime.deckA.get()
                            || !deliverLibraryDrop()
                            || !selectStartupWorkspace(QStringLiteral("performance"))) {
                            qCritical() << "[startup-smoke] Library workspace, player drop or saved startup modes did not route correctly";
                            app.exit(2);
                            return;
                        }
                        const auto waitForDeliveredGrid = [&runtime](int expected) {
                            QElapsedTimer wait;
                            wait.start();
                            do {
                                const auto report = runtime.controllerManager->flx10JogDiagnostics(1);
                                if (report.value(QStringLiteral("connected")).toBool()
                                    && report.value(QStringLiteral("gridEntriesDelivered")).toInt() == expected)
                                    return true;
                                QCoreApplication::processEvents();
                                QThread::msleep(5);
                            } while (wait.elapsed() < 2000);
                            return false;
                        };
                        if (startupFlx10Smoke) {
                            const auto installGridFixture = [&runtime](int entries, double spacing) {
                                std::vector<TrackData::BeatMarker> fixtureGrid(entries);
                                for (int i = 0; i < entries; ++i) {
                                    auto& beat = fixtureGrid[i];
                                    beat.positionSec = 0.01 + i * spacing;
                                    beat.isDownbeat = i % 4 == 0;
                                    beat.beatInBar = i % 4 + 1;
                                }
                                auto* trackData = runtime.deckA->getTrackData();
                                auto gridInfo = trackData->getBeatGridInfo();
                                gridInfo.lockedByUser = true;
                                trackData->setBpmData(128.0, 480, 48000.0, std::move(fixtureGrid),
                                                      trackData->getConfidenceInfo(), std::move(gridInfo), true);
                            };
                            installGridFixture(32, 0.015);
                            const auto sentPadMode = [&runtime](const QByteArray& title) {
                                QElapsedTimer wait;
                                wait.start();
                                do {
                                    const auto report = runtime.controllerManager->flx10JogDiagnostics(1);
                                    const auto fragments = report.value(QStringLiteral("xx39")).toStringList();
                                    const auto cue = QByteArray::fromHex(report.value(QStringLiteral("xx30")).toByteArray());
                                    if (report.value(QStringLiteral("connected")).toBool() && cue.size() == 128
                                        && report.value(QStringLiteral("gridEntriesDelivered")).toInt() == 32
                                        && cue[10] == 1 && fragments.size() == 3
                                        && QByteArray::fromHex(fragments.front().toLatin1()).mid(7).startsWith(title))
                                        return true;
                                    QCoreApplication::processEvents();
                                    QThread::msleep(5);
                                } while (wait.elapsed() < 2000);
                                return false;
                            };
                            const bool sentHotCue = sentPadMode(QByteArrayLiteral("HOT CUE"));
                            runtime.midiManager->selectPerformancePadMode(
                                QStringLiteral("deckA"), static_cast<int>(MidiPadMode::PadFx));
                            if (!sentHotCue || !sentPadMode(QByteArrayLiteral("PAD FX"))) {
                                const auto report = runtime.controllerManager->flx10JogDiagnostics(1);
                                qCritical() << "[startup-smoke] FLX10 jog delivery:" << runtime.controllerManager->flx10Status()
                                            << "grid queued" << report.value(QStringLiteral("gridEntriesQueued"))
                                            << "grid delivered" << report.value(QStringLiteral("gridEntriesDelivered"))
                                            << "pad fragments" << report.value(QStringLiteral("xx39")).toStringList().size()
                                            << "hot cue mode delivered" << sentHotCue;
                                app.exit(2);
                                return;
                            }
                            qInfo() << "[startup-smoke] FLX10 HID delivered HOT CUE, PAD FX and a two-fragment grid";
                            // Fit 18 fragments into the short synthetic track to exercise the
                            // captured transaction size. This fixture is for transport testing.
                            installGridFixture(523, 0.001);
                            if (!waitForDeliveredGrid(523)) {
                                qCritical() << "[startup-smoke] FLX10 did not receive the updated 523-entry grid";
                                app.exit(2);
                                return;
                            }
                            qInfo() << "[startup-smoke] FLX10 HID delivered the updated 523-entry grid";
                            for (int level = 0; level <= 5; ++level) {
                                const int phase = level == 0 ? 3599 : level * 600;
                                const QVariantMap options {{QStringLiteral("phase"), phase}};
                                if (!runtime.controllerManager->configureFlx10JogCueTest(1, 0x80, level, 4, options)) {
                                    app.exit(2);
                                    return;
                                }
                                QElapsedTimer wait;
                                wait.start();
                                bool delivered = false;
                                do {
                                    const auto report = runtime.controllerManager->flx10JogDiagnostics(1);
                                    delivered = report.value(QStringLiteral("cueState")).toInt() == level
                                        && report.value(QStringLiteral("cueCode")).toInt() == 4
                                        && report.value(QStringLiteral("phaseTicks")).toInt() == phase;
                                    if (!delivered) {
                                        QCoreApplication::processEvents();
                                        QThread::msleep(5);
                                    }
                                } while (!delivered && wait.elapsed() < 1500);
                                if (!delivered) {
                                    qCritical() << "[startup-smoke] FLX10 did not receive cue level" << level;
                                    app.exit(2);
                                    return;
                                }
                            }
                            runtime.controllerManager->setFlx10JogCueTest(1, 0x80, -1, 0);
                            qInfo() << "[startup-smoke] FLX10 HID delivered all six Hot Cue levels and phase overrides";
                        }
                        const auto* sourceRail = window->findChild<QQuickItem*>(QStringLiteral("librarySourceRail"));
                        const auto* headerSource = window->findChild<QQuickItem*>(QStringLiteral("sourceSelectorButton"));
                        const auto* categories = window->findChild<QQuickItem*>(QStringLiteral("aioLibraryCategoryRail"));
                        auto* artist = window->findChild<QQuickItem*>(QStringLiteral("aioLibraryArtistTile"));
                        auto* tracks = window->findChild<QQuickItem*>(QStringLiteral("aioLibraryTracksTile"));
                        const auto categoryRailAligned = [&] {
                            const auto side = headerSource ? headerSource->width() : 0;
                            return side > 0 && sourceRail && !sourceRail->isVisible()
                                && categories && categories->isVisible() && categories->width() == side
                                && artist && artist->size() == QSizeF(side, side)
                                && artist->mapToScene({0, 0}) == QPointF(0, side);
                        };
                        QMetaObject::invokeMethod(window, "setAllInOneMode", Q_ARG(QVariant, QVariant(true)));
                        window->setProperty("activeMainTab", QStringLiteral("library"));
                        QElapsedTimer railDelay;
                        railDelay.start();
                        while (!categoryRailAligned() && railDelay.elapsed() < 750) {
                            QCoreApplication::processEvents();
                            QThread::msleep(2);
                        }
                        if (!categoryRailAligned() || !tracks
                            || !QMetaObject::invokeMethod(artist, "clicked")
                            || browser->property("aioBrowseScreen") != QStringLiteral("artist")
                            || !QMetaObject::invokeMethod(tracks, "clicked")
                            || browser->property("aioBrowseScreen") != QStringLiteral("home")) {
                            std::fprintf(stderr, "[startup-smoke] Performance Library categories are misaligned or do not navigate\n");
                            app.exit(2);
                            return;
                        }

                        const QSize previousSize = window->size();
                        const double previousScale = runtime.uiScaleController->scale();
                        window->resize(800, 600);
                        runtime.uiScaleController->setScale(1.4);
                        const auto* categoryScroll = window->findChild<QQuickItem*>(QStringLiteral("aioLibraryCategoryScroll"));
                        railDelay.restart();
                        while (categoryScroll && categoryScroll->property("contentHeight").toDouble() <= categoryScroll->height()
                               && railDelay.elapsed() < 750) {
                            QCoreApplication::processEvents();
                            QThread::msleep(2);
                        }
                        browser->setProperty("aioFocusZone", QStringLiteral("nav"));
                        browser->setProperty("aioNavCursorIndex", 7);
                        const auto* folder = window->findChild<QQuickItem*>(QStringLiteral("aioLibraryFolderTile"));
                        if (!categoryScroll || categoryScroll->property("contentY").toDouble() <= 0
                            || !folder || folder->mapRectToItem(categoryScroll, folder->boundingRect()).bottom() > categoryScroll->height() + 0.5) {
                            std::fprintf(stderr, "[startup-smoke] Performance Library category cursor does not reveal the last square tile\n");
                            app.exit(2);
                            return;
                        }
                        runtime.uiScaleController->setScale(previousScale);
                        window->resize(previousSize);
                        browser->setProperty("aioNavCursorIndex", 2);
                        browser->setProperty("aioFocusZone", QStringLiteral("tracks"));
                        auto* quickWindow = qobject_cast<QQuickWindow*>(window);
                        const QString swipeTrackPath = runtime.deckA->trackFilePath();
                        const auto findSwipeRow = [&](auto&& self, QQuickItem* item) -> QQuickItem* {
                            if (!item || !item->isVisible())
                                return nullptr;
                            if (item->objectName() == QStringLiteral("libraryTrackRow")
                                && item->property("rowFilePath") == swipeTrackPath)
                                return item;
                            for (auto* child : item->childItems()) {
                                if (auto* row = self(self, child))
                                    return row;
                            }
                            return nullptr;
                        };
                        const auto verifySwipe = [&](int direction, DjEngine& target, const QString& screenshot) {
                            window->setProperty("activeMainTab", QStringLiteral("library"));
                            railDelay.restart();
                            QQuickItem* row = nullptr;
                            while (railDelay.elapsed() < 750) {
                                QCoreApplication::processEvents();
                                row = findSwipeRow(findSwipeRow, quickWindow->contentItem());
                                if (row && row->width() >= 640)
                                    break;
                                QThread::msleep(2);
                            }
                            if (!row || row->width() < 640)
                                return false;
                            target.ejectTrack();
                            if (startupFlx10Smoke && &target == runtime.deckA.get()) {
                                if (!waitForDeliveredGrid(0)) {
                                    qCritical() << "[startup-smoke] FLX10 did not receive the empty grid after eject";
                                    return false;
                                }
                                qInfo() << "[startup-smoke] FLX10 HID delivered an empty grid after eject";
                            }
                            const qreal menuWidth = row->property(direction > 0 ? "deckActionW" : "miscActionW").toDouble();
                            const qreal detent = row->property("swipeDetent").toDouble();
                            const qreal loadDistance = row->property("swipeLoadDistance").toDouble();
                            const QPointF start = row->mapToScene(row->boundingRect().center());
                            const auto send = [window, start, direction](QEvent::Type type, qreal distance,
                                                                         Qt::MouseButton button, Qt::MouseButtons buttons) {
                                const QPointF position = start + QPointF(distance * direction, 0);
                                QMouseEvent event(type, position, window->mapToGlobal(position), button, buttons, Qt::NoModifier);
                                QCoreApplication::sendEvent(window, &event);
                            };
                            send(QEvent::MouseButtonPress, 0, Qt::LeftButton, Qt::LeftButton);
                            send(QEvent::MouseMove, menuWidth * 0.6, Qt::NoButton, Qt::LeftButton);
                            send(QEvent::MouseButtonRelease, menuWidth * 0.6, Qt::LeftButton, Qt::NoButton);
                            if (row->property("swipeRestX").toDouble() != direction * menuWidth || target.hasTrack())
                                return false;
                            capture(screenshot, nullptr, 220);

                            send(QEvent::MouseButtonPress, 0, Qt::LeftButton, Qt::LeftButton);
                            send(QEvent::MouseMove, detent / 2, Qt::NoButton, Qt::LeftButton);
                            const bool held = row->property("swipeX").toDouble() == direction * menuWidth;
                            const qreal commit = detent + loadDistance + 8;
                            send(QEvent::MouseMove, commit, Qt::NoButton, Qt::LeftButton);
                            auto* hint = row->findChild<QObject*>(QStringLiteral("trackSwipeQuickLoadHint"));
                            const bool armed = hint && hint->property("armed").toBool() && !target.hasTrack();
                            capture(screenshot + QStringLiteral("-armed"));
                            send(QEvent::MouseButtonRelease, commit, Qt::LeftButton, Qt::NoButton);
                            railDelay.restart();
                            while (!target.hasTrack() && railDelay.elapsed() < 1500) {
                                QCoreApplication::processEvents();
                                QThread::msleep(2);
                            }
                            const bool loaded = target.hasTrack() && target.trackFilePath() == swipeTrackPath;
                            if (!held || !armed || !loaded) {
                                std::fprintf(stderr, "[startup-smoke] Swipe %d: detent=%d armed=%d loaded=%d, tab=%s, load error=%s\n",
                                             direction, held, armed, loaded,
                                             qPrintable(window->property("activeMainTab").toString()),
                                             qPrintable(target.trackLoadError()));
                            }
                            return held && armed && loaded;
                        };
                        if (!quickWindow || swipeTrackPath.isEmpty()
                            || !verifySwipe(1, *runtime.deckB, QStringLiteral("library-swipe-right"))
                            || !verifySwipe(-1, *runtime.deckA, QStringLiteral("library-swipe-left"))) {
                            std::fprintf(stderr, "[startup-smoke] Library swipe detents or direct deck loads failed\n");
                            app.exit(2);
                            return;
                        }
                        runtime.deckB->ejectTrack();
                        QMetaObject::invokeMethod(window, "setAllInOneMode", Q_ARG(QVariant, QVariant(false)));
                        window->setProperty("showLibrary", true);
                        window->setProperty("activeMainTab", QStringLiteral("library"));
                        if (!capturePath.isEmpty()) {
                            window->resize(1280, 800);
                            capture(QStringLiteral("performance-library-rail"));
                            window->setProperty("showLibrary", false);
                            window->setProperty("activeMainTab", QStringLiteral("performance"));
                            QMetaObject::invokeMethod(window, "requestAppClose");
                            capture(QStringLiteral("exit-manual-backup"));
                            QMetaObject::invokeMethod(window, "cancelAppClosePrompt");
                            for (const auto& size : {QSize(1280, 720), QSize(1280, 800), QSize(1366, 768),
                                                     QSize(1920, 1080), QSize(2560, 1440), QSize(3840, 2160)}) {
                                window->resize(size);
                                capture(QStringLiteral("performance-%1x%2").arg(size.width()).arg(size.height()));
                            }
                            window->resize(1280, 800);
                            const auto sendPointer = [window](const char* name, bool click) {
                                auto* item = window->findChild<QQuickItem*>(QString::fromLatin1(name));
                                if (!item || !item->isVisible() || !item->window())
                                    return static_cast<QQuickWindow*>(nullptr);
                                auto* target = item->window();
                                const auto point = item->mapToScene({item->width() / 2, item->height() / 2});
                                const auto send = [target, point](QEvent::Type type, Qt::MouseButton button,
                                                                 Qt::MouseButtons buttons) {
                                    QMouseEvent event(type, point, target->mapToGlobal(point),
                                                      button, buttons, Qt::NoModifier);
                                    QCoreApplication::sendEvent(target, &event);
                                };
                                QEnterEvent enter(point, point, target->mapToGlobal(point));
                                QCoreApplication::sendEvent(target, &enter);
                                send(QEvent::MouseMove, Qt::NoButton, Qt::NoButton);
                                if (click) {
                                    send(QEvent::MouseButtonPress, Qt::LeftButton, Qt::LeftButton);
                                    send(QEvent::MouseButtonRelease, Qt::LeftButton, Qt::NoButton);
                                }
                                return target;
                            };
                            sendPointer("samplerNavigation", false);
                            capture(QStringLiteral("header-navigation-hover"));
                            sendPointer("systemMonitorReadout", true);
                            capture(QStringLiteral("header-latency"));
                            sendPointer("systemMonitorReadout", true);
                            QMetaObject::invokeMethod(window, "openTopBarPullDown");
                            capture(QStringLiteral("header-quick-access"));
                            sendPointer("headerViewButton", true);
                            capture(QStringLiteral("header-view-menu"));
                            sendPointer("headerViewButton", true);
                            QMetaObject::invokeMethod(window, "closeTopBarPullDown");
                            {
                                // A press anywhere below the pulled-down tray folds it back up.
                                QMetaObject::invokeMethod(window, "openTopBarPullDown");
                                QElapsedTimer settle;
                                settle.start();
                                while (settle.elapsed() < 1500 && window->property("topBarPullProgress").toDouble() < 0.99)
                                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                                if (window->property("topBarPullProgress").toDouble() < 0.99) {
                                    std::fprintf(stderr, "[startup-smoke] Quick access tray did not open (%f)\n",
                                                 window->property("topBarPullProgress").toDouble());
                                    app.exit(2);
                                    return;
                                }
                                // Press on something that handles clicks itself (a MouseArea well below the tray), which
                                // is where a plain press handler would never see the click.
                                QPointF away(window->width() * 0.5, window->height() * 0.7);
                                for (auto* candidate : window->findChildren<QQuickItem*>()) {
                                    if (!candidate->isVisible() || candidate->objectName() == QLatin1String("quickTrayScrim")
                                        || !QByteArray(candidate->metaObject()->className()).startsWith("QQuickMouseArea"))
                                        continue;
                                    const QPointF center = candidate->mapToScene(QPointF(candidate->width() / 2, candidate->height() / 2));
                                    if (candidate->width() > 20 && candidate->height() > 20 && center.y() > window->height() * 0.5
                                        && center.y() < window->height() - 20 && center.x() > 20 && center.x() < window->width() - 20) {
                                        away = center;
                                        break;
                                    }
                                }
                                window->setProperty("topBarPullDragging", true); // no animation: the value changes at once
                                for (const auto type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
                                    QMouseEvent event(type, away, window->mapToGlobal(away.toPoint()), Qt::LeftButton,
                                                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
                                    QCoreApplication::sendEvent(window, &event);
                                }
                                QCoreApplication::processEvents();
                                window->setProperty("topBarPullDragging", false);
                                if (window->property("topBarPullProgress").toDouble() > 0.001) {
                                    std::fprintf(stderr, "[startup-smoke] Click away did not fold the quick access tray up\n");
                                    app.exit(2);
                                    return;
                                }
                            }
                            if (auto* effectPanel = window->findChild<QQuickItem*>(QStringLiteral("effectPanelHandle"))) {
                                runtime.fxManager->setEffectType(1, QStringLiteral("Echo"));
                                runtime.fxManager->setWetDry(1, 0.35f);
                                QMetaObject::invokeMethod(effectPanel, "clicked");
                                window->resize(1024, 600);
                                capture(QStringLiteral("performance-beat-fx-1024x600"), nullptr, 220);
                                window->resize(1280, 720);
                                capture(QStringLiteral("performance-beat-fx-1280x720"));
                                window->resize(1920, 1080);
                                capture(QStringLiteral("performance-beat-fx-1920x1080"));
                                QMetaObject::invokeMethod(effectPanel, "clicked");
                                window->resize(1280, 800);
                            }
                            window->setProperty("activeMainTab", QStringLiteral("source"));
                            capture(QStringLiteral("source-selection"));
                            window->setProperty("activeMainTab", QStringLiteral("sampler"));
                            capture(QStringLiteral("sampler"));
                            if (!capturePath.isEmpty() && runtime.sampler) {
                                // Sequencer view with a few locks and a recorded motion lane.
                                for (int step : {0, 4, 8, 12}) runtime.sampler->setSequencerStep(0, step, true);
                                runtime.sampler->setStepLock(0, 4, QStringLiteral("ratchet"), 3);
                                runtime.sampler->setStepLock(0, 8, QStringLiteral("probability"), 50);
                                runtime.sampler->setStepLock(0, 12, QStringLiteral("pitch"), 7);
                                if (auto* panel = window->findChild<QQuickItem*>(QStringLiteral("samplerPanel")))
                                    { panel->setProperty("sequencerMode", true); }
                                capture(QStringLiteral("sampler-sequencer"));
                                if (auto* panel = window->findChild<QQuickItem*>(QStringLiteral("samplerPanel")))
                                    panel->setProperty("sequencerMode", false);
                            }
                            window->setProperty("activeMainTab", QStringLiteral("fx"));
                            capture(QStringLiteral("effects"));
                            if (!capturePath.isEmpty()) {
                                runtime.fxManager->setEffectType(1, QStringLiteral("Echo"));
                                runtime.fxManager->setWetDry(1, 0.5f);
                                runtime.fxManager->setBeatDivision(1, 0.5f);
                                runtime.fxManager->setUnitEnabled(1, true);
                                if (runtime.sampler) {
                                    runtime.sampler->loadDrumKit(0, true);
                                    QEventLoop loading;
                                    QTimer::singleShot(1500, &loading, &QEventLoop::quit);
                                    loading.exec();
                                    const auto drumSlots = runtime.sampler->slotList();
                                    const auto drumSteps = runtime.sampler->sequencerSteps();
                                    if (drumSlots.size() < 8 || !drumSlots[0].toMap().value("loaded").toBool()
                                        || drumSlots[0].toMap().value("name").toString() != QStringLiteral("Kick")
                                        || drumSteps.value(0).toList().value(4).toInt() != 127
                                        || drumSteps.value(2).toList().value(4).toInt() != 110) {
                                        qCritical() << "[startup-smoke] Drum kit did not load into the sampler bank";
                                        app.exit(2);
                                        return;
                                    }
                                }
                                capture(QStringLiteral("effects-rmx-echo"));
                                window->resize(1024, 600);
                                capture(QStringLiteral("effects-rmx-1024x600"), nullptr, 220);
                                window->resize(1920, 1080);
                                capture(QStringLiteral("effects-rmx-1920x1080"));
                                window->resize(1280, 800);
                                runtime.fxManager->setUnitEnabled(1, false);
                            }
                            window->setProperty("activeMainTab", QStringLiteral("performance"));
                            window->setProperty("fourDeckMode", true);
                            capture(QStringLiteral("performance-four-decks"));
                            window->setProperty("fourDeckMode", false);
                            QMetaObject::invokeMethod(window, "setAllInOneMode", Q_ARG(QVariant, QVariant(true)));
                            capture(QStringLiteral("aio-performance"));
                            if (!capturePath.isEmpty()) {
                                window->resize(1920, 1080);
                                capture(QStringLiteral("aio-performance-1920x1080"));
                                window->resize(1366, 768);
                                capture(QStringLiteral("aio-performance-1366x768"));
                                window->resize(1280, 800);
                            }
                            // Terminal interface: built in memory, driven with real mouse/keyboard byte sequences.
                            {
                                TerminalUiServices services;
                                services.decks = {runtime.deckA.get(), runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()};
                                services.parameters = runtime.parameterStore.get();
                                services.mixer = runtime.mixerControl.get();
                                services.library = runtime.libraryTableModel.get();
                                services.fx = runtime.fxManager.get();
                                services.sampler = runtime.sampler.get();
                                services.settings = runtime.settingsManager;
                                TerminalUi tui(std::move(services));
                                tui.setFixedSize(120, 38);
                                const auto fail = [&](const char* what) {
                                    std::fprintf(stderr, "[startup-smoke] Terminal UI: %s\n%s\n", what, qPrintable(tui.frameString()));
                                    app.exit(2);
                                };
                                if (!tui.start(false)) { fail("did not start"); return; }
                                tui.renderFrame();
                                for (const char* label : {"DECK 1", "DECK 2", "MIXER", "BEAT FX", "CROSSFADER", "KEYLOCK", "LOOP IN", "HOT CUE"})
                                    if (tui.find(QString::fromLatin1(label)).x() < 0) { fail(label); return; }
                                // SGR mouse press + release, exactly as a terminal sends it
                                const auto sgrClick = [&](int column, int row, int button = 0) {
                                    tui.feedInput(QStringLiteral("\x1b[<%1;%2;%3M\x1b[<%1;%2;%3m").arg(button).arg(column + 1).arg(row + 1).toUtf8());
                                };
                                DjEngine* deckOne = runtime.deckA.get();
                                const bool keyBefore = deckOne->property("keylock").toBool();
                                const QPoint keylock = tui.find(QStringLiteral("KEYLOCK"));
                                sgrClick(keylock.x() + 2, keylock.y());
                                if (deckOne->property("keylock").toBool() == keyBefore) { fail("click on KEYLOCK did not toggle the key lock"); return; }
                                sgrClick(keylock.x() + 2, keylock.y());
                                if (deckOne->property("keylock").toBool() != keyBefore) { fail("second click on KEYLOCK did not toggle back"); return; }
                                // Crossfader: click at the far right, right click resets
                                const QPoint cross = tui.find(QStringLiteral("CROSSFADER"));
                                sgrClick(cross.x() + 23, cross.y() + 1);
                                if (runtime.parameterStore->getParameter(QStringLiteral("crossfader")) < 0.85f) { fail("click at the right of the crossfader did not move it"); return; }
                                sgrClick(cross.x() + 23, cross.y() + 1, 2);
                                if (std::abs(runtime.parameterStore->getParameter(QStringLiteral("crossfader")) - 0.5f) > 0.01f) { fail("right click did not reset the crossfader"); return; }
                                // Wheel over the crossfader
                                tui.feedInput(QStringLiteral("\x1b[<65;%1;%2M").arg(cross.x() + 11).arg(cross.y() + 2).toUtf8());
                                if (!(runtime.parameterStore->getParameter(QStringLiteral("crossfader")) < 0.49f)) { fail("wheel did not move the crossfader"); return; }
                                // Mixer: a click on the HI slider reaches the engine of the deck
                                {
                                    const QPoint hi = tui.find(QStringLiteral("HI "));
                                    const double eqBefore = deckOne->property("eqHigh").toDouble();
                                    sgrClick(hi.x() + 8, hi.y());
                                    if (std::abs(deckOne->property("eqHigh").toDouble() - eqBefore) < 0.05) { fail("the HI slider did not change the EQ of deck 1"); return; }
                                    sgrClick(hi.x() + 8, hi.y(), 2);
                                    if (std::abs(deckOne->property("eqHigh").toDouble()) > 0.05) { fail("right click did not reset the HI EQ"); return; }
                                }
                                // Beat FX: ON puts the effect on something and switches the unit on, OFF switches it off again
                                {
                                    FxManager* fx = runtime.fxManager.get();
                                    const QPoint fxOn = tui.find(QStringLiteral("FX OFF"));
                                    if (fxOn.x() < 0) { fail("no FX OFF button"); return; }
                                    sgrClick(fxOn.x() + 2, fxOn.y());
                                    if (!fx->unitEnabled(1) || fx->property("effectType1").toString() == QLatin1String("---")
                                        || !(fx->property("masterFxUnit").toInt() == 1 || fx->property("deck1A").toBool() || fx->property("deck1B").toBool())) {
                                        fail("FX ON in the terminal did not start a routed effect"); return;
                                    }
                                    const QString before = fx->property("effectType1").toString();
                                    // The effect row sits right above the ON button; its ▶ is the last character of the row's buttons.
                                    const int effectRow = fxOn.y() - 1;
                                    const int nextColumn = tui.frameText().at(effectRow).lastIndexOf(QChar(0x25B6));
                                    if (nextColumn < 0) { fail("no next-effect button"); return; }
                                    sgrClick(nextColumn, effectRow);
                                    if (fx->property("effectType1").toString() == before) { fail("the next-effect button did not change the effect"); return; }
                                    const QPoint fxOff = tui.find(QStringLiteral("FX ON"));
                                    sgrClick(fxOff.x() + 2, fxOff.y());
                                    if (fx->unitEnabled(1)) { fail("FX OFF in the terminal did not switch the effect off"); return; }
                                }
                                // Pad mode and keyboard
                                const QPoint loopMode = tui.find(QStringLiteral("JUMP"));
                                sgrClick(loopMode.x() + 2, loopMode.y());
                                if (tui.find(QStringLiteral("+16")).x() < 0) { fail("JUMP mode did not show its pads"); return; }
                                tui.feedInput("\t");
                                tui.feedInput("k");
                                if (!runtime.deckB->property("keylock").toBool()) { fail("Tab then k did not change the key lock of deck 2"); return; }
                                tui.feedInput("k");
                                // Waveform zoom: "+" shows less time, the label follows
                                {
                                    const QPoint label = tui.find(QStringLiteral("12s"));
                                    if (label.x() < 0) { fail("the waveform window length is not shown"); return; }
                                    sgrClick(label.x() + 6, label.y());
                                    if (tui.find(QStringLiteral("8s ")).x() < 0) { fail("the + button did not zoom the waveform in"); return; }
                                    const QPoint again = tui.find(QStringLiteral("8s "));
                                    sgrClick(again.x() - 3, again.y());
                                    if (tui.find(QStringLiteral("12s")).x() < 0) { fail("the - button did not zoom the waveform back out"); return; }
                                }
                                // Tabs
                                tui.feedInput("\x1bOR");
                                if (tui.find(QStringLiteral("Audio driver")).x() < 0) { fail("F3 did not open the settings"); return; }
                                const QPoint libraryTab = (tui.feedInput("\x1bOP"), tui.find(QStringLiteral("LIBRARY")));
                                sgrClick(libraryTab.x() + 2, libraryTab.y());
                                if (tui.find(QStringLiteral("Search:")).x() < 0) { fail("the LIBRARY tab did not open"); return; }
                                tui.feedInput("zzzz-no-such-track");
                                if (tui.find(QStringLiteral("Search: zzzz-no-such-track")).x() < 0) { fail("typing in the library did not fill the search field"); return; }
                                tui.feedInput("\x1b");      // clears the search
                                tui.feedInput("\x1b");      // back to the decks
                                if (tui.find(QStringLiteral("KEYLOCK")).x() < 0) { fail("Esc did not return to the decks"); return; }
                                tui.setFixedSize(60, 20);
                                tui.renderFrame();
                                if (tui.find(QStringLiteral("too small")).x() < 0) { fail("a small terminal did not show the size hint"); return; }
                                // A big terminal: everything still fits and still reacts
                                tui.setFixedSize(220, 64);
                                tui.renderFrame();
                                for (const char* label : {"DECK 1", "DECK 2", "MIXER", "BEAT FX", "PLATTER", "KEYLOCK", "DELETE"})
                                    if (tui.find(QString::fromLatin1(label)).x() < 0) { fail(label); return; }
                                const QPoint bigKey = tui.find(QStringLiteral("KEYLOCK"));
                                const bool bigBefore = deckOne->property("keylock").toBool();
                                sgrClick(bigKey.x() + 2, bigKey.y());
                                if (deckOne->property("keylock").toBool() == bigBefore) { fail("click on KEYLOCK in a big terminal did not toggle the key lock"); return; }
                                sgrClick(bigKey.x() + 2, bigKey.y());
                                if (!capturePath.isEmpty()) {
                                    QFile big(QDir(capturePath).filePath(QStringLiteral("terminal-ui-big.txt")));
                                    if (big.open(QIODevice::WriteOnly | QIODevice::Truncate))
                                        big.write(tui.frameString().toUtf8());
                                }
                                tui.setFixedSize(120, 38);
                                tui.renderFrame();
                                if (!capturePath.isEmpty()) {
                                    QFile dump(QDir(capturePath).filePath(QStringLiteral("terminal-ui.txt")));
                                    if (dump.open(QIODevice::WriteOnly | QIODevice::Truncate))
                                        dump.write(tui.frameString().toUtf8());
                                }
                                tui.stop();
                            }
                            // Song requests: switched on, a guest's POST over the network lands in the wish list.
                            {
                                QTcpServer probe;
                                probe.listen(QHostAddress::Any, 0);
                                const quint16 requestPort = probe.serverPort();
                                probe.close();
                                auto& requests = *runtime.songRequests;
                                requests.setPort(requestPort);
                                requests.setEnabled(true);
                                if (!requests.running()) {
                                    std::fprintf(stderr, "[startup-smoke] Song requests did not start: %s\n", qPrintable(requests.lastError()));
                                    app.exit(2);
                                    return;
                                }
                                QTcpSocket guest;
                                guest.connectToHost(QHostAddress::LocalHost, requestPort);
                                const QByteArray form = "text=Daft+Punk+-+One+More+Time&name=Anna";
                                if (guest.waitForConnected(2000)) {
                                    guest.write("POST /request HTTP/1.1\r\nHost: x\r\nContent-Length: " + QByteArray::number(form.size())
                                                + "\r\n\r\n" + form);
                                    guest.waitForReadyRead(3000);
                                }
                                QElapsedTimer wishWait;
                                wishWait.start();
                                while (requests.store().rowCount() < 1 && wishWait.elapsed() < 4000)
                                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                                if (requests.store().rowCount() != 1
                                    || requests.store().textAt(0) != QStringLiteral("Daft Punk - One More Time")) {
                                    std::fprintf(stderr, "[startup-smoke] A request sent over the network did not reach the wish list\n");
                                    app.exit(2);
                                    return;
                                }
                                {
                                    // The guest's page now lists the wish (a snapshot is published a moment after a change).
                                    QEventLoop settle;
                                    QTimer::singleShot(700, &settle, &QEventLoop::quit);
                                    settle.exec();
                                    QTcpSocket again;
                                    again.connectToHost(QHostAddress::LocalHost, requestPort);
                                    QByteArray pageBytes;
                                    if (again.waitForConnected(2000)) {
                                        again.write("GET / HTTP/1.1\r\nHost: x\r\nAccept-Language: en\r\n\r\n");
                                        while (again.state() != QAbstractSocket::UnconnectedState && again.waitForReadyRead(2000))
                                            pageBytes += again.readAll();
                                        pageBytes += again.readAll();
                                    }
                                    if (!pageBytes.contains("Your requests") || !pageBytes.contains("Daft Punk - One More Time")) {
                                        std::fprintf(stderr, "[startup-smoke] The guest page does not show the guest's own wish\n");
                                        app.exit(2);
                                        return;
                                    }
                                }
                                {
                                    QElapsedTimer indexWait;
                                    indexWait.start();
                                    while (requests.librarySize() == 0 && indexWait.elapsed() < 6000)
                                        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                                    const auto rows = runtime.libraryDb->trackTitleList();
                                    if (!rows.empty()) {
                                        // The library of the smoke run has tracks: a wish with the words of a title in reverse order
                                        // must find that very track.
                                        if (requests.librarySize() != static_cast<int>(rows.size())) {
                                            std::fprintf(stderr, "[startup-smoke] The request index has %d of %zu library tracks\n",
                                                         requests.librarySize(), rows.size());
                                            app.exit(2);
                                            return;
                                        }
                                        QStringList words = (rows[0][2] + QLatin1Char(' ') + rows[0][1]).split(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}]+")),
                                                                                                             Qt::SkipEmptyParts);
                                        std::reverse(words.begin(), words.end());
                                        const int before = requests.store().rowCount();
                                        requests.addWish(words.join(QLatin1Char(' ')), QStringLiteral("DJ"));
                                        const int row = requests.store().rowCount() - 1;
                                        if (row < before || requests.store().data(requests.store().index(row), SongRequestStore::StatusRole).toString()
                                                != QStringLiteral("available")
                                            || requests.store().matchedTrackIdAt(row) != rows[0][0]) {
                                            std::fprintf(stderr, "[startup-smoke] A wish for a library title was not matched to its track (%s)\n",
                                                         qPrintable(words.join(QLatin1Char(' '))));
                                            app.exit(2);
                                            return;
                                        }
                                        requests.store().remove(requests.store().data(requests.store().index(row), SongRequestStore::IdRole).toInt());
                                    }
                                }
                                requests.store().submit(QStringLiteral("Robyn - Dancing On My Own"), QStringLiteral("Eva"), QStringLiteral("other"));
                                requests.store().setStatus(requests.store().data(requests.store().index(1), SongRequestStore::IdRole).toInt(), 2);
                                if (auto* panel = window->findChild<QObject*>(QStringLiteral("songRequestsPanel"))) {
                                    QMetaObject::invokeMethod(panel, "open");
                                    capture(QStringLiteral("song-requests"), nullptr, 400);
                                    QMetaObject::invokeMethod(panel, "close");
                                } else {
                                    std::fprintf(stderr, "[startup-smoke] The song requests panel is missing\n");
                                    app.exit(2);
                                    return;
                                }
                                requests.setEnabled(false);
                            }
                            // Dual-screen mode: a second window is the second player; the select
                            // wheel follows the window that was used last.
                            {
                                runtime.dualScreen->setEnabled(true);
                                QElapsedTimer opening;
                                opening.start();
                                while (!runtime.dualScreen->secondWindow() && opening.elapsed() < 5000)
                                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                                QQuickWindow* second = runtime.dualScreen->secondWindow();
                                if (!second) {
                                    qCritical() << "[startup-smoke] The second window of the dual-screen mode did not open";
                                    app.exit(2);
                                    return;
                                }
                                second->resize(1280, 800);
                                if (!capturePath.isEmpty()) {
                                    // Every deck gets the same track and deck C is the tempo master: how do both windows look?
                                    const QString file = runtime.deckA->property("trackFilePath").toString();
                                    for (DjEngine* other : {runtime.deckB.get(), runtime.deckC.get(), runtime.deckD.get()})
                                        other->loadTrack(file);
                                    QEventLoop settle;
                                    QTimer::singleShot(2500, &settle, &QEventLoop::quit);
                                    settle.exec();
                                    runtime.deckC->makeSyncMaster();
                                    runtime.deckA->play();
                                    runtime.deckC->play();
                                    QTimer::singleShot(600, &settle, &QEventLoop::quit);
                                    settle.exec();
                                }
                                capture(QStringLiteral("dual-screen-1"));
                                capture(QStringLiteral("dual-screen-2"), second, 600);
                                if (!capturePath.isEmpty()) {
                                    window->setProperty("masterViewActive", true);
                                    second->setProperty("masterViewActive", true);
                                    capture(QStringLiteral("dual-master-1"));
                                    capture(QStringLiteral("dual-master-2"), second, 600);
                                    window->setProperty("masterViewActive", false);
                                    second->setProperty("masterViewActive", false);
                                    runtime.deckA->pause();
                                    runtime.deckC->pause();
                                }
                                const QString firstTitle = window->title();
                                const QString secondTitle = second->title();
                                if (!firstTitle.contains(QStringLiteral("Screen 1")) || !firstTitle.contains(QStringLiteral("Player A"))
                                    || !secondTitle.contains(QStringLiteral("Screen 2")) || !secondTitle.contains(QStringLiteral("Player B"))) {
                                    std::fprintf(stderr, "[startup-smoke] Dual-screen window titles are wrong: %s | %s\n", qPrintable(firstTitle), qPrintable(secondTitle));
                                    qCritical() << "[startup-smoke] Dual-screen window titles are wrong:" << firstTitle << secondTitle;
                                    app.exit(2);
                                    return;
                                }
                                // Two players per screen: window 1 = A + C, window 2 = B + D, and each window talks to
                                // its own decks under the names deckA / deckB.
                                {
                                    const auto letters = [](QObject* w) { return w->property("localLetters").toStringList().mid(0, 2).join(QString()); };
                                    const auto engineNamed = [](QObject* w, const char* name) {
                                        return qvariant_cast<QObject*>(QQmlEngine::contextForObject(w)->contextProperty(QString::fromLatin1(name)));
                                    };
                                    if (letters(window) != QStringLiteral("AC") || letters(second) != QStringLiteral("BD")
                                        || !firstTitle.contains(QStringLiteral("A + C")) || !secondTitle.contains(QStringLiteral("B + D"))) {
                                        qCritical() << "[startup-smoke] Two players per screen: wrong decks" << letters(window) << letters(second) << firstTitle << secondTitle;
                                        app.exit(2);
                                        return;
                                    }
                                    if (engineNamed(window, "deckA") != runtime.deckA.get() || engineNamed(window, "deckB") != runtime.deckC.get()
                                        || engineNamed(second, "deckA") != runtime.deckB.get() || engineNamed(second, "deckB") != runtime.deckD.get()) {
                                        qCritical() << "[startup-smoke] Two players per screen: windows are wired to the wrong engines";
                                        app.exit(2);
                                        return;
                                    }
                                    // "Load to Deck B" means the real deck B, even though this window calls its second deck
                                    // "deckB" while that is deck C.
                                    auto* library = window->findChild<QObject*>(QStringLiteral("librarySection"));
                                    // "Load to Deck B" must mean the real deck B, although this window calls its second deck
                                    // "deckB" while that is deck C. Loading itself is covered elsewhere; here the lookup is checked.
                                    QVariant resolvedB, resolvedC, letterOfSecond;
                                    QMetaObject::invokeMethod(window, "engineForLetter", Q_RETURN_ARG(QVariant, resolvedB),
                                                              Q_ARG(QVariant, QStringLiteral("B")));
                                    QMetaObject::invokeMethod(window, "engineForLetter", Q_RETURN_ARG(QVariant, resolvedC),
                                                              Q_ARG(QVariant, QStringLiteral("C")));
                                    QMetaObject::invokeMethod(window, "realLetterOfLocal", Q_RETURN_ARG(QVariant, letterOfSecond),
                                                              Q_ARG(QVariant, QStringLiteral("B")));
                                    if (!library || resolvedB.value<QObject*>() != runtime.deckB.get()
                                        || resolvedC.value<QObject*>() != runtime.deckC.get()
                                        || letterOfSecond.toString() != QStringLiteral("C")) {
                                        std::fprintf(stderr, "[startup-smoke] Dual screen: \"Load to Deck B\" does not reach the real deck B (library=%d B=%d C=%d second=%s)\n",
                                                     library != nullptr, resolvedB.value<QObject*>() == runtime.deckB.get(),
                                                     resolvedC.value<QObject*>() == runtime.deckC.get(), qPrintable(letterOfSecond.toString()));
                                        app.exit(2);
                                        return;
                                    }
                                    runtime.dualScreen->setPlayersPerScreen(1);
                                    QCoreApplication::processEvents();
                                    if (letters(window) != QStringLiteral("AB") || letters(second) != QStringLiteral("BA")
                                        || engineNamed(window, "deckB") != runtime.deckB.get() || engineNamed(second, "deckB") != runtime.deckA.get()) {
                                        qCritical() << "[startup-smoke] One player per screen: wrong decks" << letters(window) << letters(second);
                                        app.exit(2);
                                        return;
                                    }
                                    runtime.dualScreen->setPlayersPerScreen(2);
                                    QCoreApplication::processEvents();
                                }
                                // A click makes a window the screen the select wheel drives.
                                const auto click = [](QQuickWindow* target) {
                                    const QPoint at(target->width() / 2, target->height() / 2);
                                    QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), QPointF(target->mapToGlobal(at)),
                                                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
                                    QCoreApplication::sendEvent(target, &press);
                                    QMouseEvent release(QEvent::MouseButtonRelease, QPointF(at), QPointF(target->mapToGlobal(at)),
                                                        Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
                                    QCoreApplication::sendEvent(target, &release);
                                    QCoreApplication::processEvents();
                                };
                                click(second);
                                const bool secondActive = second->property("isActiveScreen").toBool()
                                    && !window->property("isActiveScreen").toBool();
                                click(static_cast<QQuickWindow*>(window));
                                const bool firstActive = window->property("isActiveScreen").toBool()
                                    && !second->property("isActiveScreen").toBool();
                                if (!secondActive || !firstActive) {
                                    std::fprintf(stderr, "[startup-smoke] wheel follow %d %d\n", secondActive, firstActive);
                                    qCritical() << "[startup-smoke] The select wheel does not follow the clicked window"
                                                << secondActive << firstActive;
                                    app.exit(2);
                                    return;
                                }
                                runtime.dualScreen->setEnabled(false);
                                QElapsedTimer closing;
                                closing.start();
                                while (runtime.dualScreen->secondWindow() && closing.elapsed() < 2000)
                                    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                                QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
                                if (window->title() != QStringLiteral("BrockDJ")) {
                                    qCritical() << "[startup-smoke] Leaving dual-screen mode did not restore the title";
                                    app.exit(2);
                                    return;
                                }
                            }
                            window->setProperty("activeMainTab", QStringLiteral("library"));
                            capture(QStringLiteral("aio-performance-library-rail"));
                            window->setProperty("activeMainTab", QStringLiteral("settings"));
                            QElapsedTimer settingsDelay;
                            settingsDelay.start();
                            while (!window->findChild<QQuickItem*>(QStringLiteral("audioSettingsScroll"))
                                   && settingsDelay.elapsed() < 8000) {
                                QCoreApplication::processEvents();
                                QThread::msleep(2);
                            }
                            capture(QStringLiteral("aio-settings"), nullptr, 700);
                            if (!capturePath.isEmpty()) {
                                // Every settings page, once, so layout problems show up in the screenshots.
                                QQuickItem* panel = nullptr;
                                for (auto* item : window->findChildren<QQuickItem*>())
                                    if (QByteArray(item->metaObject()->className()).startsWith("SettingsPanel")) { panel = item; break; }
                                if (panel)
                                    for (int page : {1, 4, 9, 6, 2, 11, 12, 10, 8, 3, 7, 5}) {
                                        panel->setProperty("selectedCategory", page);
                                        capture(QStringLiteral("settings-page-%1").arg(page), nullptr, 400);
                                    }
                                if (panel) panel->setProperty("selectedCategory", 0);
                            }
                            {
                                // The encoder: turning changes the category, pushing goes into the page, back returns.
                                QQuickItem* panel = nullptr;
                                for (auto* item : window->findChildren<QQuickItem*>())
                                    if (QByteArray(item->metaObject()->className()).startsWith("SettingsPanel")) { panel = item; break; }
                                if (panel) {
                                    panel->setProperty("selectedCategory", 0);
                                    panel->setProperty("navZone", QStringLiteral("categories"));
                                    QMetaObject::invokeMethod(panel, "navBrowse", Q_ARG(QVariant, QVariant(1)));
                                    const int moved = panel->property("selectedCategory").toInt();
                                    QMetaObject::invokeMethod(panel, "navPress");
                                    const QString inside = panel->property("navZone").toString();
                                    QMetaObject::invokeMethod(panel, "navBack");
                                    const QString outside = panel->property("navZone").toString();
                                    panel->setProperty("selectedCategory", 0);
                                    if (moved != 1 || inside != QStringLiteral("content") || outside != QStringLiteral("categories")) {
                                        std::fprintf(stderr, "[startup-smoke] Settings encoder: category %d, zone %s / %s\n", moved,
                                                     qPrintable(inside), qPrintable(outside));
                                        app.exit(2);
                                        return;
                                    }
                                }
                            }
                            window->setProperty("showDevelopmentControls", true);
                            if (auto* diagnostics = sendPointer("openComponentGallery", false)) {
                                capture(QStringLiteral("development-controls"), diagnostics);
                                sendPointer("openComponentGallery", true);
                                capture(QStringLiteral("component-gallery"), diagnostics);
                            }
                            window->setProperty("showDevelopmentControls", false);
                        }
                        window->setProperty("allowDirectClose", true);
                        if (!window->close()) {
                            qCritical() << "[startup-smoke] Initialized root rejected close";
                            app.exit(2);
                            return;
                        }
                        qInfo() << "[startup-smoke] Initialized root close accepted";
                        app.exit(0);
                    });
                }
            }
        });
    };

    QTimer startupSmokeTimeout;
    if (startupCloseSmoke) {
        startupSmokeTimeout.setSingleShot(true);
        QObject::connect(&startupSmokeTimeout, &QTimer::timeout, &app, [&app]() {
            qCritical() << "[startup-smoke] Startup/close path exceeded its deadline";
            app.exit(2);
        });
    }

    engine.load(url);
    logStartupStep("QML load requested");

    if (!engine.rootObjects().isEmpty()) {
        runtime.rootObjectForStartup = engine.rootObjects().first();
        if (auto* rootWindow = qobject_cast<QWindow*>(engine.rootObjects().first())) {
            qDebug() << "[main] Root window found, setting size and visibility";

            if (auto* quickWindow = qobject_cast<QQuickWindow*>(rootWindow)) {
                QObject::connect(quickWindow, &QWindow::windowStateChanged, &app,
                                 [&runtime](Qt::WindowState state) {
                                     if (runtime.renderPressurePolicy) {
                                         runtime.renderPressurePolicy->setWindowMinimized(
                                             state == Qt::WindowMinimized);
                                     }
                                 });
                runtime.renderPressurePolicy->setWindowMinimized(
                    quickWindow->windowState() == Qt::WindowMinimized);

                const bool usingVulkan = (QQuickWindow::graphicsApi() == QSGRendererInterface::Vulkan);
                if (usingVulkan) {
                    // The application has no Qt Quick 3D content. Avoiding the
                    // otherwise unused depth attachment saves shared iGPU memory
                    // bandwidth and a Vulkan render-target transition per frame.
                    QQuickGraphicsConfiguration cfg = quickWindow->graphicsConfiguration();
                    cfg.setDepthBufferFor2D(false);
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
                    const QString cacheMode = qEnvironmentVariable("BROCKDJ_VK_CACHE").trimmed().toLower();
                    const bool resetCache = (cacheMode == "reset");
                    const bool enableCache = resetCache || cacheMode.isEmpty()
                        || cacheMode == "1" || cacheMode == "on" || cacheMode == "true";

                    if (enableCache) {
                        const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
                        QDir().mkpath(cacheDir);
                        const QString cacheFile = cacheDir + "/vk_pipeline_cache.bin";
                        if (resetCache)
                            QFile::remove(cacheFile);

                        cfg.setPipelineCacheSaveFile(cacheFile);
                        if (!resetCache)
                            cfg.setPipelineCacheLoadFile(cacheFile);

                        QFileInfo cacheInfo(cacheFile);
                        if (cacheInfo.exists())
                            qDebug() << "[main] Vulkan pipeline cache:" << cacheFile << cacheInfo.size() << "bytes";
                        else
                            qDebug() << "[main] Vulkan pipeline cache (new):" << cacheFile;
                    } else {
                        qDebug() << "[main] Vulkan pipeline cache disabled (BROCKDJ_VK_CACHE=0)";
                    }
#endif
                    quickWindow->setGraphicsConfiguration(cfg);
                }

                QObject::connect(
                    quickWindow,
                    &QQuickWindow::sceneGraphInitialized,
                    &app,
                    [quickWindow, &startupTimer, renderDiagnostics]() {
                    const auto* renderer = quickWindow->rendererInterface();
                    const auto graphicsApi = renderer
                        ? renderer->graphicsApi() : QSGRendererInterface::Unknown;
                    qInfo() << "[startup] Scene graph initialized"
                            << startupTimer.elapsed() << "ms"
                            << "backend=" << graphicsApiName(graphicsApi);
                    if (renderDiagnostics) {
                        qInfo() << "[render-diagnostics] scene graph initialized"
                                << "thread=" << QThread::currentThread();
                    }

                    },
                    static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));

                if (renderDiagnostics) {
                    auto* diagnosticsFilter = new RenderDiagnosticsEventFilter(quickWindow);
                    quickWindow->installEventFilter(diagnosticsFilter);
                    QObject::connect(
                        quickWindow, &QQuickWindow::sceneGraphInvalidated,
                        &app, [] {
                            qInfo() << "[render-diagnostics] scene graph invalidated"
                                    << "thread=" << QThread::currentThread();
                        }, Qt::DirectConnection);
                    QObject::connect(
                        quickWindow, &QWindow::screenChanged,
                        &app, [quickWindow](QScreen* screen) {
                            qInfo() << "[render-diagnostics] screen changed"
                                    << "screen=" << (screen ? screen->name() : QString())
                                    << "dpr=" << quickWindow->devicePixelRatio()
                                    << "refresh=" << (screen ? screen->refreshRate() : 0.0);
                        });
                }

                QObject::connect(
                    quickWindow,
                    &QQuickWindow::sceneGraphError,
                    &app,
                    [&app, &startupTimer](QQuickWindow::SceneGraphError error,
                                          const QString& message) {
                    qWarning() << "[startup] Scene graph error" << error << message
                               << "at" << startupTimer.elapsed() << "ms";
                    QMetaObject::invokeMethod(&app, [&app] { app.exit(-1); },
                                              Qt::QueuedConnection);
                    },
                    Qt::DirectConnection);

                QObject::connect(
                    quickWindow,
                    &QQuickWindow::beforeRendering,
                    &app,
                    [&startupTimer]() {
                    qDebug() << "[startup] First render started" << startupTimer.elapsed() << "ms";
                    },
                    static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));

                QObject::connect(
                    quickWindow,
                    &QQuickWindow::afterRendering,
                    &app,
                    [&startupTimer, quickWindow, startupCloseSmoke,
                     &startupSoftwareFrameRendered, &app]() {
                    qDebug() << "[startup] FIRST FRAME RENDERED" << startupTimer.elapsed() << "ms";
                    if (startupCloseSmoke) {
                        const auto* renderer = quickWindow->rendererInterface();
                        if (!renderer
                            || renderer->graphicsApi() != QSGRendererInterface::Software) {
                            qCritical() << "[startup-smoke] First frame used a non-software backend:"
                                        << graphicsApiName(renderer
                                            ? renderer->graphicsApi()
                                            : QSGRendererInterface::Unknown);
                            QMetaObject::invokeMethod(&app, [&app] { app.exit(2); },
                                                      Qt::QueuedConnection);
                            return;
                        }
                        startupSoftwareFrameRendered.store(true, std::memory_order_release);
                    }
                    },
                    static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));

                QObject::connect(
                    quickWindow,
                    &QQuickWindow::afterRendering,
                    &app,
                    [&app, &initialiseRuntime]() {
                    QMetaObject::invokeMethod(&app, initialiseRuntime, Qt::QueuedConnection);
                    },
                    static_cast<Qt::ConnectionType>(Qt::DirectConnection | Qt::SingleShotConnection));
            }

            rootWindow->show();
            logStartupStep("Root window shown");

            if (startupEarlyCloseSmoke) {
                runtime.stopping = true;
                rootWindow->setProperty("allowDirectClose", true);
                QTimer::singleShot(0, &app, [rootWindow, &app] {
                    if (!rootWindow->close()) {
                        qCritical() << "[startup-smoke] Early root close was rejected";
                        app.exit(2);
                        return;
                    }
                    qInfo() << "[startup-smoke] Early root close accepted";
                    app.exit(0);
                });
            }

#if defined(Q_OS_MACOS)
            // macOS requires extra steps to properly show the window
            rootWindow->raise();
            rootWindow->requestActivate();
            qDebug() << "[main] macOS: Window raised and activated";
#endif
        } else {
            qCritical() << "[main] Root object is not a QWindow!";
            ApplicationLifecycle::shutdownApplication(runtime);
            return -1;
        }
    } else {
        qCritical() << "[main] No root objects found after loading QML!";
        ApplicationLifecycle::shutdownApplication(runtime);
        return -1;
    }

    auto* exitGate = new AppExitGate(&app);
    runtime.exitGate = exitGate;
    exitGate->setHandler([&runtime](bool manualBackup) {
        ApplicationLifecycle::performExitTeardown(runtime, manualBackup);
        QCoreApplication::quit();
    });
    ApplicationLifecycle::setQmlContextProperty(
        engine, QmlContextProperty::AppExit, exitGate);

    if (startupCloseSmoke)
        startupSmokeTimeout.start(startupEarlyCloseSmoke ? 10000 : 30000);
    const int ret = app.exec();
    startupSmokeTimeout.stop();
    ApplicationLifecycle::shutdownApplication(runtime);

    if (startupCloseSmoke && !startupEarlyCloseSmoke && !startupSmokeReady && ret == 0)
        return 2;
    return ret;
}
