#pragma once

#include <QObject>
#include <juce_core/juce_core.h>
#include <juce_data_structures/juce_data_structures.h>
#include <QString>
#include <QStringList>
#include <QPointer>
#include <QLockFile>
#include <QTimer>
#include <memory>
#include <QVariantMap>
#include "analysis/AnalysisOptions.h"

class AudioDeviceService;
class QNetworkReply;

class SettingsManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QVariantMap activeAudioSetup READ activeAudioSetup NOTIFY activeAudioSetupChanged)
    Q_PROPERTY(QString audioDeviceType READ getAudioDeviceType WRITE setAudioDeviceType NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioOutputDevice READ getAudioOutputDevice WRITE setAudioOutputDevice NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioMasterDeviceType READ getAudioMasterDeviceType WRITE setAudioMasterDeviceType NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioMasterOutputDevice READ getAudioMasterOutputDevice WRITE setAudioMasterOutputDevice NOTIFY audioSettingsChanged)
    Q_PROPERTY(int audioMasterFirstChannel READ getAudioMasterFirstChannel WRITE setAudioMasterFirstChannel NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioHeadphonesDeviceType READ getAudioHeadphonesDeviceType WRITE setAudioHeadphonesDeviceType NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioHeadphonesOutputDevice READ getAudioHeadphonesOutputDevice WRITE setAudioHeadphonesOutputDevice NOTIFY audioSettingsChanged)
    Q_PROPERTY(int audioHeadphonesFirstChannel READ getAudioHeadphonesFirstChannel WRITE setAudioHeadphonesFirstChannel NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioBoothDeviceType READ getAudioBoothDeviceType WRITE setAudioBoothDeviceType NOTIFY audioSettingsChanged)
    Q_PROPERTY(QString audioBoothOutputDevice READ getAudioBoothOutputDevice WRITE setAudioBoothOutputDevice NOTIFY audioSettingsChanged)
    Q_PROPERTY(int audioBoothFirstChannel READ getAudioBoothFirstChannel WRITE setAudioBoothFirstChannel NOTIFY audioSettingsChanged)
    Q_PROPERTY(int audioSampleRate READ getAudioSampleRate WRITE setAudioSampleRate NOTIFY audioSettingsChanged)
    Q_PROPERTY(int audioBufferSize READ getAudioBufferSize WRITE setAudioBufferSize NOTIFY audioSettingsChanged)
    Q_PROPERTY(bool flx10ControllerSupportEnabled READ flx10ControllerSupportEnabled WRITE setFlx10ControllerSupportEnabled NOTIFY controllerSettingsChanged)
    Q_PROPERTY(bool flx10DisplayOnly READ flx10DisplayOnly WRITE setFlx10DisplayOnly NOTIFY controllerSettingsChanged)
    Q_PROPERTY(int flx10HostUsbPort READ flx10HostUsbPort WRITE setFlx10HostUsbPort NOTIFY controllerSettingsChanged)
    Q_PROPERTY(bool loadLock READ loadLock WRITE setLoadLock NOTIFY liveSettingsChanged)
    Q_PROPERTY(QString recordingDirectory READ recordingDirectory WRITE setRecordingDirectory NOTIFY liveSettingsChanged)
    Q_PROPERTY(bool splitCue READ splitCue WRITE setSplitCue NOTIFY liveSettingsChanged)
    Q_PROPERTY(bool masterMono READ masterMono WRITE setMasterMono NOTIFY liveSettingsChanged)
    Q_PROPERTY(bool smartCue READ smartCue WRITE setSmartCue NOTIFY liveSettingsChanged)
    Q_PROPERTY(bool autoCueEnabled READ autoCueEnabled WRITE setAutoCueEnabled NOTIFY liveSettingsChanged)
    Q_PROPERTY(int autoCueThresholdDb READ autoCueThresholdDb WRITE setAutoCueThresholdDb NOTIFY liveSettingsChanged)
    Q_PROPERTY(int endWarningSeconds READ endWarningSeconds WRITE setEndWarningSeconds NOTIFY liveSettingsChanged)
    Q_PROPERTY(bool tightDoubleSync READ tightDoubleSync WRITE setTightDoubleSync NOTIFY tightDoubleSyncChanged)
    Q_PROPERTY(bool instantDoubles READ instantDoubles WRITE setInstantDoubles NOTIFY instantDoublesChanged)
    Q_PROPERTY(bool usbLibraryReadEnabled READ usbLibraryReadEnabled WRITE setUsbLibraryReadEnabled NOTIFY usbSettingsChanged)
    Q_PROPERTY(bool usbLibraryWriteEnabled READ usbLibraryWriteEnabled WRITE setUsbLibraryWriteEnabled NOTIFY usbSettingsChanged)
    Q_PROPERTY(bool stemsEnabled READ stemsEnabled WRITE setStemsEnabled NOTIFY stemsEnabledChanged)
    Q_PROPERTY(bool stemsGpuAcceleration READ stemsGpuAcceleration WRITE setStemsGpuAcceleration NOTIFY stemsGpuAccelerationChanged)
    Q_PROPERTY(bool soundColorAdjustEnabled READ soundColorAdjustEnabled WRITE setSoundColorAdjustEnabled NOTIFY soundColorAdjustEnabledChanged)
    Q_PROPERTY(int crossfaderEffect READ crossfaderEffect WRITE setCrossfaderEffect NOTIFY crossfaderEffectChanged)
    Q_PROPERTY(double crossfaderEffectAmount READ crossfaderEffectAmount WRITE setCrossfaderEffectAmount NOTIFY crossfaderEffectChanged)
    Q_PROPERTY(QString timeStretchBackend READ timeStretchBackend WRITE setTimeStretchBackend NOTIFY timeStretchBackendChanged)
    Q_PROPERTY(QVariantMap linkDisplay READ linkDisplay NOTIFY linkDisplayChanged)
    Q_PROPERTY(int waveformRenderStyle READ waveformRenderStyle WRITE setWaveformRenderStyle
               NOTIFY waveformRenderStyleChanged)
    Q_PROPERTY(double waveformPlayheadPosition READ waveformPlayheadPosition WRITE setWaveformPlayheadPosition
               NOTIFY waveformPlayheadPositionChanged)
    Q_PROPERTY(bool previousRunUnclean READ previousRunUnclean CONSTANT)
    Q_PROPERTY(QString beatAnalysisEngine READ beatAnalysisEngine WRITE setBeatAnalysisEngine NOTIFY analysisSettingsChanged)
    Q_PROPERTY(bool beatThisAvailable READ beatThisAvailable CONSTANT)
    Q_PROPERTY(bool beatThisFullInstalled READ beatThisFullInstalled NOTIFY beatModelChanged)
    Q_PROPERTY(bool beatModelDownloading READ beatModelDownloading NOTIFY beatModelChanged)
    Q_PROPERTY(double beatModelProgress READ beatModelProgress NOTIFY beatModelChanged)
    Q_PROPERTY(QString beatModelError READ beatModelError NOTIFY beatModelChanged)
    Q_PROPERTY(QString analysisProfile READ analysisProfile WRITE setAnalysisProfile NOTIFY analysisSettingsChanged)
    Q_PROPERTY(int analysisMinBpm READ analysisMinBpm WRITE setAnalysisMinBpm NOTIFY analysisSettingsChanged)
    Q_PROPERTY(int analysisMaxBpm READ analysisMaxBpm WRITE setAnalysisMaxBpm NOTIFY analysisSettingsChanged)
    Q_PROPERTY(QString previousRunWarningMessage READ previousRunWarningMessage CONSTANT)

    Q_PROPERTY(double crossfaderPosition READ getCrossfaderPosition WRITE setCrossfaderPosition NOTIFY crossfaderSettingsChanged)
    Q_PROPERTY(double crossfaderSharpness READ getCrossfaderSharpness WRITE setCrossfaderSharpness NOTIFY crossfaderSettingsChanged)
    Q_PROPERTY(QString crossfaderCurveMode READ getCrossfaderCurveMode WRITE setCrossfaderCurveMode NOTIFY crossfaderSettingsChanged)
    Q_PROPERTY(QString crossfaderAssignA READ getCrossfaderAssignA WRITE setCrossfaderAssignA NOTIFY crossfaderSettingsChanged)
    Q_PROPERTY(QString crossfaderAssignB READ getCrossfaderAssignB WRITE setCrossfaderAssignB NOTIFY crossfaderSettingsChanged)
    Q_PROPERTY(QString crossfaderAssignC READ getCrossfaderAssignC WRITE setCrossfaderAssignC NOTIFY crossfaderSettingsChanged)
    Q_PROPERTY(QString crossfaderAssignD READ getCrossfaderAssignD WRITE setCrossfaderAssignD NOTIFY crossfaderSettingsChanged)

public:
    QString recordingDirectory() const;
    void setRecordingDirectory(const QString& directory);
    static SettingsManager& getInstance();

    explicit SettingsManager(QObject* parent = nullptr);

    void init(const QString& configDirectory = {});
    QString beatAnalysisEngine() const;
    void setBeatAnalysisEngine(const QString& value);
    bool beatThisAvailable() const;
    bool beatThisFullInstalled() const;
    bool beatModelDownloading() const;
    double beatModelProgress() const { return m_beatModelProgress; }
    QString beatModelError() const { return m_beatModelError; }
    Q_INVOKABLE QString beatAnalysisDiagnostics() const;
    Q_INVOKABLE void installBeatThisFull();
    Q_INVOKABLE void cancelBeatThisFullDownload();
    Q_INVOKABLE void removeBeatThisFull();
    QString analysisProfile() const;
    void setAnalysisProfile(const QString& profile);
    int analysisMinBpm() const;
    int analysisMaxBpm() const;
    void setAnalysisMinBpm(int value);
    void setAnalysisMaxBpm(int value);
    analysis::AnalysisOptions analysisOptions() const;
    void shutdown();

    juce::ApplicationProperties& getAppProperties() { return appProperties; }

    QString getConfigDirectoryPath() const;
    QString getMappingsDirectoryPath() const;

    QString getMidiInputIdentifier() const;
    void setMidiInputIdentifier(const QString& identifier);

    QString getMidiOutputIdentifier() const;
    void setMidiOutputIdentifier(const QString& identifier);

    QString getSelectedController() const;
    void setSelectedController(const QString& controllerName);

    QString getSelectedMappingFile() const;
    void setSelectedMappingFile(const QString& mappingFileName);

    QString getAudioDeviceType() const;
    void setAudioDeviceType(const QString& deviceType);

    QString getAudioOutputDevice() const;
    void setAudioOutputDevice(const QString& deviceName);

    QString getAudioMasterDeviceType() const;
    void setAudioMasterDeviceType(const QString& deviceType);
    QString getAudioMasterOutputDevice() const;
    void setAudioMasterOutputDevice(const QString& deviceName);
    int getAudioMasterFirstChannel() const;
    void setAudioMasterFirstChannel(int firstChannel);

    QString getAudioHeadphonesDeviceType() const;
    void setAudioHeadphonesDeviceType(const QString& deviceType);
    QString getAudioHeadphonesOutputDevice() const;
    void setAudioHeadphonesOutputDevice(const QString& deviceName);
    int getAudioHeadphonesFirstChannel() const;
    void setAudioHeadphonesFirstChannel(int firstChannel);

    QString getAudioBoothDeviceType() const;
    void setAudioBoothDeviceType(const QString& deviceType);
    QString getAudioBoothOutputDevice() const;
    void setAudioBoothOutputDevice(const QString& deviceName);
    int getAudioBoothFirstChannel() const;
    void setAudioBoothFirstChannel(int firstChannel);

    Q_INVOKABLE QStringList getAvailableAudioDeviceTypes() const;
    Q_INVOKABLE QStringList getAvailableAudioOutputDevices(const QString& deviceType) const;
    Q_INVOKABLE bool hasAvailableAudioOutputDevices(const QString& deviceType) const;
    Q_INVOKABLE void refreshAudioDeviceLists();
    Q_INVOKABLE void setAudioConfiguration(const QString& deviceType,
                                           const QString& masterOutputDevice,
                                           int masterFirstChannel,
                                           const QString& headphonesOutputDevice,
                                           int headphonesFirstChannel,
                                           const QString& boothOutputDevice,
                                           int boothFirstChannel,
                                           int sampleRate,
                                           int bufferSize);
    void persistActiveAudioConfiguration(const QString& deviceType,
                                         const QString& outputDevice,
                                         int sampleRate,
                                         int bufferSize);
    void setAudioDeviceService(AudioDeviceService* service);
    QVariantMap activeAudioSetup() const;
    Q_INVOKABLE float microphonePeak() const;
    Q_INVOKABLE void applyMicrophoneSettings();

    int getAudioSampleRate() const;
    void setAudioSampleRate(int sampleRate);

    int getAudioBufferSize() const;
    void setAudioBufferSize(int bufferSize);

    bool flx10ControllerSupportEnabled() const;
    bool flx10DisplayOnly() const;
    void setFlx10DisplayOnly(bool enabled);
    void setFlx10ControllerSupportEnabled(bool enabled);
    // USB port of the DDJ-FLX10 this computer uses: 0 unknown, 1 A, 2 B.
    int flx10HostUsbPort() const;
    void setFlx10HostUsbPort(int port);

    bool loadLock() const { return getUiState("loadLock", "1") != "0"; }
    bool splitCue() const { return getUiState("splitCue", "0") == "1"; }
    bool masterMono() const { return getUiState("masterMono", "0") == "1"; }
    bool smartCue() const { return getUiState("smartCue", "0") == "1"; }
    void setSmartCue(bool enabled) { setUiState("smartCue", enabled ? "1" : "0"); emit liveSettingsChanged(); }
    bool autoCueEnabled() const { return getUiState("autoCueEnabled", "1") != "0"; }
    int autoCueThresholdDb() const;
    int endWarningSeconds() const;
    void setLoadLock(bool enabled) { setUiState("loadLock", enabled ? "1" : "0"); emit liveSettingsChanged(); }
    void setSplitCue(bool enabled) { setUiState("splitCue", enabled ? "1" : "0"); emit liveSettingsChanged(); }
    void setMasterMono(bool enabled) { setUiState("masterMono", enabled ? "1" : "0"); emit liveSettingsChanged(); }
    void setAutoCueEnabled(bool enabled) { setUiState("autoCueEnabled", enabled ? "1" : "0"); emit liveSettingsChanged(); }
    void setAutoCueThresholdDb(int value);
    void setEndWarningSeconds(int value);
    bool tightDoubleSync() const;
    bool instantDoubles() const;
    void setInstantDoubles(bool enabled);
    bool usbLibraryReadEnabled() const;
    void setUsbLibraryReadEnabled(bool enabled);
    bool usbLibraryWriteEnabled() const;
    void setUsbLibraryWriteEnabled(bool enabled);
    bool stemsEnabled() const;
    void setStemsEnabled(bool enabled);
    bool stemsGpuAcceleration() const;
    void setStemsGpuAcceleration(bool enabled);
    void setTightDoubleSync(bool enabled);
    bool soundColorAdjustEnabled() const;
    void setSoundColorAdjustEnabled(bool enabled);
    int crossfaderEffect() const;
    void setCrossfaderEffect(int effect);
    double crossfaderEffectAmount() const;
    void setCrossfaderEffectAmount(double amount);
    QString timeStretchBackend() const;
    void setTimeStretchBackend(const QString& backend);
    QVariantMap linkDisplay() const;
    Q_INVOKABLE void setLinkDisplayOption(const QString& key, int index);
    int waveformRenderStyle() const;
    void setWaveformRenderStyle(int style);
    double waveformPlayheadPosition() const;
    void setWaveformPlayheadPosition(double position);

    // Generic persisted UI/layout state (mode, deck count, panel visibility, ...).
    // Stored under a "UI/" key prefix in the user properties file.
    Q_INVOKABLE QString getUiState(const QString& key, const QString& fallback = QString()) const;
    Q_INVOKABLE void setUiState(const QString& key, const QString& value);

    // Several BrockDJ windows can run on one computer. Everything is shared
    // between them except the state that defines what *this* window is (link
    // role, player slot, single/4-deck mode). That lives in a small file per
    // running instance: the first process is instance 1 (which also inherits
    // the values saved before this existed), the next free number follows.
    [[nodiscard]] int instanceIndex() const { return m_instanceIndex; }
    // Writes this instance's changes into the shared settings file without
    // losing changes other running instances made to it, and picks those up.
    // Audio, MIDI and controller choices stay per instance (second window onward).
    void persistSettings();

    // Settings that may be mirrored between linked computers (storage keys).
    // Audio, MIDI, paths, window layout and link roles are never in this set.
    [[nodiscard]] static bool isSyncableSetting(const QString& storageKey);
    // [{key, value, stamp}] for every syncable setting that has been set.
    [[nodiscard]] QVariantList syncableSnapshot() const;
    // A linked computer changed a syncable setting; newer (by stamp) wins.
    void applyRemoteSetting(const QString& storageKey, const QString& value, qint64 stampMs);
    void noteSettingWritten(const QString& storageKey);
    Q_INVOKABLE QString getInstanceState(const QString& key, const QString& fallback = QString()) const;
    Q_INVOKABLE void setInstanceState(const QString& key, const QString& value);

    bool previousRunUnclean() const { return m_previousRunUnclean; }
    QString previousRunWarningMessage() const;
    void markCleanShutdown();

    Q_INVOKABLE void flushToDisk();

    Q_INVOKABLE void setRequestManualBackupOnExit(bool requested) { m_requestManualBackupOnExit = requested; }
    bool requestManualBackupOnExit() const { return m_requestManualBackupOnExit; }

    double getCrossfaderPosition() const;
    void setCrossfaderPosition(double position);

    double getCrossfaderSharpness() const;
    void setCrossfaderSharpness(double sharpness);

    QString getCrossfaderCurveMode() const;
    void setCrossfaderCurveMode(const QString& mode);

    QString getCrossfaderAssignA() const;
    void setCrossfaderAssignA(const QString& assign);
    QString getCrossfaderAssignB() const;
    void setCrossfaderAssignB(const QString& assign);
    QString getCrossfaderAssignC() const;
    void setCrossfaderAssignC(const QString& assign);
    QString getCrossfaderAssignD() const;
    void setCrossfaderAssignD(const QString& assign);

signals:
    void activeAudioSetupChanged();
    void usbSettingsChanged();
    void localRbSettingsChanged();
    void liveSettingsChanged();
    void analysisSettingsChanged();
    void beatModelChanged();
    void audioSettingsChanged();
    void controllerSettingsChanged();
    void tightDoubleSyncChanged();
    void instantDoublesChanged();
    void stemsEnabledChanged();
    void stemsGpuAccelerationChanged();
    void soundColorAdjustEnabledChanged();
    void crossfaderEffectChanged();
    void timeStretchBackendChanged();
    void linkDisplayChanged();
    void waveformRenderStyleChanged();
    void waveformPlayheadPositionChanged();
    void crossfaderSettingsChanged();
    void syncableSettingChanged(const QString& storageKey, const QString& value, qint64 stampMs);

private:
    void claimInstance();
    void seedInstanceLocalSettings();
    void syncSharedSettings();
    juce::StringPairArray m_syncedSnapshot; // settings as of the last load/write of the shared file
    juce::Time m_syncedFileTime;
    QTimer* m_syncTimer = nullptr;
    bool m_applyingRemote = false;
    std::unique_ptr<QLockFile> m_instanceLock;
    int m_instanceIndex = 1;
    QString m_instanceFile;
    ~SettingsManager() = default;
    SettingsManager(const SettingsManager&) = delete;
    SettingsManager& operator=(const SettingsManager&) = delete;

    juce::ApplicationProperties appProperties;
    bool m_previousRunUnclean = false;
    bool m_requestManualBackupOnExit = false;
    QPointer<AudioDeviceService> m_audioDeviceService;
    QPointer<QNetworkReply> m_beatModelReply;
    double m_beatModelProgress = 0.0;
    QString m_beatModelError;

    juce::PropertiesFile* getUserSettingsOrNull();
    void ensureMappingsDirectoryExists() const;
};

class AppConfig final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(bool firstRunCompleted READ firstRunCompleted
               NOTIFY firstRunCompletedChanged)

public:
    explicit AppConfig(QObject* parent = nullptr);

    void init(const QString& configDirectoryPath);
    [[nodiscard]] bool firstRunCompleted() const noexcept
    {
        return m_firstRunCompleted;
    }
    Q_INVOKABLE void completeFirstRun(bool persist);

signals:
    void firstRunCompletedChanged();

private:
    void load();
    void save();

    QString m_filePath;
    bool m_firstRunCompleted = false;
};
