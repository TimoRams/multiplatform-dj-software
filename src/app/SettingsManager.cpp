#include "SettingsManager.h"
#include <QSettings>
#include <QDateTime>
#include "audio/AudioEngine.h"
#include "UiPreferences.h"
#include "audio/device/AudioDeviceService.h"
#include "audio/device/AudioDeviceUtils.h"
#include "waveform/render/WaveformRenderMath.h"
#include <algorithm>
#include <cmath>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QNetworkReply>
#if BROCKDJ_HAS_BEAT_THIS
#include "analysis/neural/BeatThis.h"
#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#endif
#include <QString>
#include <QStringList>
#include <QXmlStreamReader>
#include <QXmlStreamWriter>
#include <juce_audio_devices/juce_audio_devices.h>

QString SettingsManager::recordingDirectory() const { return getUiState("recordingDirectory", ""); }
void SettingsManager::setRecordingDirectory(const QString& directory)
{
    if (recordingDirectory() == directory) return;
    setUiState("recordingDirectory", directory); emit liveSettingsChanged();
}

namespace {
juce::PropertiesFile* userSettings(SettingsManager& manager)
{
    return manager.getAppProperties().getUserSettings();
}

const juce::PropertiesFile* userSettings(const SettingsManager& manager)
{
    return const_cast<SettingsManager&>(manager).getAppProperties().getUserSettings();
}

QString readStringSetting(const SettingsManager& manager, const char* key, const char* fallback = "")
{
    const auto* settings = userSettings(manager);
    if (settings == nullptr)
        return QString();

    return QString::fromUtf8(settings->getValue(key, fallback).toRawUTF8());
}

int readIntSetting(const SettingsManager& manager, const char* key, int fallback)
{
    const auto* settings = userSettings(manager);
    if (settings == nullptr)
        return fallback;

    return settings->getValue(key, juce::String(std::to_string(fallback))).getIntValue();
}

bool readBoolSetting(const SettingsManager& manager, const char* key, bool fallback)
{
    const auto* settings = userSettings(manager);
    if (settings == nullptr)
        return fallback;

    return settings->getBoolValue(key, fallback);
}

double readDoubleSetting(const SettingsManager& manager, const char* key, double fallback)
{
    const auto* settings = userSettings(manager);
    if (settings == nullptr)
        return fallback;

    return settings->getValue(key, juce::String(fallback)).getDoubleValue();
}

QString normalizeCrossfaderAssign(const QString& assign)
{
    if (assign == QLatin1String("A") || assign == QLatin1String("B") || assign == QLatin1String("T"))
        return assign;
    return QStringLiteral("A");
}

QString normalizeCrossfaderCurveMode(const QString& mode)
{
    if (mode == QLatin1String("linear"))
        return QStringLiteral("linear");
    return QStringLiteral("exponential");
}

template <typename Value>
bool writeSetting(SettingsManager& manager, const char* key, const Value& value)
{
    auto* settings = userSettings(manager);
    if (settings == nullptr)
        return false;

    settings->setValue(key, value);
    manager.persistSettings();
    manager.noteSettingWritten(QString::fromLatin1(key));
    return true;
}

constexpr auto kUiScaleSettingKey = "uiScale";
constexpr auto kWaveformZoomSettingKey = "waveformZoom";
}

SettingsManager& SettingsManager::getInstance()
{
    static SettingsManager instance;
    return instance;
}

SettingsManager::SettingsManager(QObject* parent)
    : QObject(parent)
{
}

void SettingsManager::init(const QString& configDirectory)
{
    juce::PropertiesFile::Options options;
    options.applicationName      = "BrockDJ";
    options.filenameSuffix       = ".xml";
    options.osxLibrarySubFolder  = "Application Support";
    options.commonToAllUsers     = false;
    options.ignoreCaseOfKeyNames = true;
    options.storageFormat        = juce::PropertiesFile::storeAsXML;
    options.millisecondsBeforeSaving = -1; // saving goes through persistSettings()

    // On Linux, PropertiesFile resolves paths as ~/folderName/ (not ~/.config/folderName/).
    // To land in the XDG-compliant ~/.config directory we must prepend ".config/".
   #if JUCE_LINUX || JUCE_BSD
    options.folderName = ".config/BrockDJ";
   #else
    options.folderName = "BrockDJ";
   #endif
    if (!configDirectory.isEmpty())
        options.folderName = QDir::toNativeSeparators(configDirectory).toStdString();

    appProperties.setStorageParameters(options);

    auto* userSettings = appProperties.getUserSettings();
    if (userSettings == nullptr)
    {
        qWarning() << "SettingsManager: getUserSettings() returned nullptr — cannot write settings!";
        return;
    }

    // Ensure the target directory exists before writing.
    userSettings->getFile().getParentDirectory().createDirectory();

    m_syncedSnapshot = userSettings->getAllProperties();
    m_syncedFileTime = userSettings->getFile().getLastModificationTime();
    claimInstance();
    seedInstanceLocalSettings();

    m_previousRunUnclean = !userSettings->getBoolValue("App/CleanShutdown", true);
    if (m_previousRunUnclean)
        qWarning() << "SettingsManager: previous run did not finish cleanly";

    userSettings->setValue("App/CleanShutdown", false);
    userSettings->setValue("App/CurrentRunStarted", juce::Time::getCurrentTime().toString(true, true));
    userSettings->setValue("ProofOfConcept_FileCreated", true);
    userSettings->setValue("LastRun", juce::Time::getCurrentTime().toString(true, true));

    // Older settings could persist a real Master device together with channel
    // -1 ("None"). That opens the hardware successfully but intentionally routes
    // no Master samples to it. Migrate that contradictory state to stereo 1-2.
    const QString savedMasterOutput = QString::fromUtf8(
        userSettings->getValue("Audio/Master/OutputDevice",
                               userSettings->getValue("Audio/OutputDevice")).toRawUTF8());
    const int savedMasterFirstChannel = userSettings->getIntValue("Audio/Master/FirstChannel", 1);
    const int normalizedMasterFirstChannel = normalizeMasterFirstChannelForOutput(
        savedMasterOutput, savedMasterFirstChannel);
    if (normalizedMasterFirstChannel != savedMasterFirstChannel) {
        userSettings->setValue("Audio/Master/FirstChannel", normalizedMasterFirstChannel);
        qInfo() << "[SettingsManager] Migrated Master output routing to channel pair"
                << normalizedMasterFirstChannel << "-" << normalizedMasterFirstChannel + 1;
    }

    persistSettings();
    m_syncTimer = new QTimer(this);
    m_syncTimer->setInterval(1500);
    connect(m_syncTimer, &QTimer::timeout, this, &SettingsManager::syncSharedSettings);
    m_syncTimer->start();

    ensureMappingsDirectoryExists();

    qDebug() << "Settings file created/loaded successfully at:"
             << QString::fromUtf8(userSettings->getFile().getFullPathName().toRawUTF8());
}

QString SettingsManager::beatAnalysisEngine() const
{
    const auto selected = getUiState(QStringLiteral("beatAnalysisEngine"), {});
    if (selected == QLatin1String("classic") || selected == QLatin1String("small")
        || selected == QLatin1String("full")) return selected;
    return beatThisAvailable() ? QStringLiteral("small") : QStringLiteral("classic");
}

void SettingsManager::setBeatAnalysisEngine(const QString& value)
{
    if (value != QLatin1String("classic") && value != QLatin1String("small") && value != QLatin1String("full")) return;
    if (value == beatAnalysisEngine()) return;
    setUiState(QStringLiteral("beatAnalysisEngine"), value);
    emit analysisSettingsChanged();
}

bool SettingsManager::beatThisAvailable() const
{
#if BROCKDJ_HAS_BEAT_THIS
    return analysis::beat_this::available();
#else
    return false;
#endif
}

bool SettingsManager::beatThisFullInstalled() const
{
#if BROCKDJ_HAS_BEAT_THIS
    return analysis::beat_this::fullInstalled();
#else
    return false;
#endif
}

bool SettingsManager::beatModelDownloading() const { return !m_beatModelReply.isNull(); }

QString SettingsManager::beatAnalysisDiagnostics() const
{
#if BROCKDJ_HAS_BEAT_THIS
    const auto diagnostics = analysis::beat_this::lastDiagnostics();
    if (!diagnostics.isEmpty()) return QString::fromUtf8(QJsonDocument::fromVariant(diagnostics).toJson());
#endif
    return {};
}

void SettingsManager::installBeatThisFull()
{
#if BROCKDJ_HAS_BEAT_THIS
    using namespace analysis::beat_this;
    if (beatModelDownloading()) return;
    m_beatModelError.clear();
    m_beatModelProgress = 0.0;
    const auto path = installedFullPath();
    auto file = std::make_shared<QSaveFile>(path);
    if (!QDir().mkpath(QFileInfo(path).absolutePath()) || !file->open(QIODevice::WriteOnly)) {
        m_beatModelError = tr("The model directory is not writable.");
        emit beatModelChanged();
        return;
    }
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto* network = new QNetworkAccessManager(this);
    QNetworkRequest request{QUrl(QString::fromLatin1(fullUrl()))};
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(120'000);
    request.setRawHeader("Accept-Encoding", "identity");
    request.setRawHeader("User-Agent", "BrockDJ/BeatThis");
    auto* reply = network->get(request);
    reply->setReadBufferSize(1024 * 1024);
    m_beatModelReply = reply;
    // QSaveFile may buffer its writes. Count received payload independently.
    const auto consume = [this, reply, file, hash] {
        const auto bytes = reply->readAll();
        if (bytes.isEmpty()) return;
        if (file->pos() + bytes.size() > fullBytes || file->write(bytes) != bytes.size()) {
            m_beatModelError = tr("The model could not be saved.");
            reply->abort();
            return;
        }
        hash->addData(bytes);
        const auto progress = static_cast<double>(file->pos()) / fullBytes;
        if (progress - m_beatModelProgress >= 0.01) {
            m_beatModelProgress = progress;
            emit beatModelChanged();
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, consume);
    connect(reply, &QNetworkReply::finished, this, [this, network, reply, file, hash, consume] {
        if (reply->error() == QNetworkReply::NoError) consume();
        if (m_beatModelError.isEmpty()) {
            if (reply->error() != QNetworkReply::NoError) {
                if (reply->error() != QNetworkReply::OperationCanceledError)
                    m_beatModelError = reply->errorString();
            } else if (file->pos() != fullBytes || hash->result().toHex() != fullHash()) {
                m_beatModelError = tr("The model size or checksum does not match.");
            } else if (!file->commit()) {
                m_beatModelError = file->errorString();
            }
        }
        if (m_beatModelError.isEmpty() && reply->error() == QNetworkReply::NoError)
            setBeatAnalysisEngine(QStringLiteral("full"));
        m_beatModelReply.clear();
        m_beatModelProgress = 0.0;
        network->deleteLater();
        emit beatModelChanged();
    });
    emit beatModelChanged();
#endif
}

void SettingsManager::cancelBeatThisFullDownload()
{
    if (m_beatModelReply) m_beatModelReply->abort();
}

void SettingsManager::removeBeatThisFull()
{
#if BROCKDJ_HAS_BEAT_THIS
    if (beatModelDownloading()) return;
    const auto path = analysis::beat_this::installedFullPath();
    m_beatModelError.clear();
    if (QFileInfo::exists(path) && !QFile::remove(path)) {
        m_beatModelError = tr("The model could not be removed.");
    } else if (beatAnalysisEngine() == QLatin1String("full")) {
        setBeatAnalysisEngine(beatThisAvailable() ? QStringLiteral("small") : QStringLiteral("classic"));
    }
    emit beatModelChanged();
#endif
}

QString SettingsManager::analysisProfile() const
{
    return getUiState(QStringLiteral("analysisProfile"), QStringLiteral("electronic")) == QLatin1String("legacy")
        ? QStringLiteral("legacy") : QStringLiteral("electronic");
}
void SettingsManager::setAnalysisProfile(const QString& value)
{
    const auto normalized = value == QLatin1String("legacy") ? QStringLiteral("legacy") : QStringLiteral("electronic");
    if (normalized == analysisProfile()) return;
    setUiState(QStringLiteral("analysisProfile"), normalized);
    emit analysisSettingsChanged();
}
int SettingsManager::analysisMinBpm() const
{
    const int fallback = analysisProfile() == QLatin1String("legacy") ? 60 : 65;
    bool valid = false;
    const int value = getUiState(analysisProfile() + QStringLiteral("/minBpm"), QString::number(fallback)).toInt(&valid);
    return std::clamp(valid ? value : fallback, 30, 299);
}
int SettingsManager::analysisMaxBpm() const
{
    const int fallback = analysisProfile() == QLatin1String("legacy") ? 200 : 190;
    bool valid = false;
    const int value = getUiState(analysisProfile() + QStringLiteral("/maxBpm"), QString::number(fallback)).toInt(&valid);
    return std::clamp(valid ? value : fallback, analysisMinBpm() + 1, 300);
}
void SettingsManager::setAnalysisMinBpm(int value)
{
    value = std::clamp(value, 30, analysisMaxBpm() - 1);
    if (analysisMinBpm() == value) return;
    setUiState(analysisProfile() + QStringLiteral("/minBpm"), QString::number(value));
    emit analysisSettingsChanged();
}
void SettingsManager::setAnalysisMaxBpm(int value)
{
    value = std::clamp(value, analysisMinBpm() + 1, 300);
    if (analysisMaxBpm() == value) return;
    setUiState(analysisProfile() + QStringLiteral("/maxBpm"), QString::number(value));
    emit analysisSettingsChanged();
}
analysis::AnalysisOptions SettingsManager::analysisOptions() const
{
    const auto selected = beatAnalysisEngine();
    const auto engine = selected == QLatin1String("full") ? analysis::BeatEngine::Full
        : selected == QLatin1String("small") ? analysis::BeatEngine::Small : analysis::BeatEngine::Classic;
    return {analysisProfile() == QLatin1String("legacy") ? analysis::AnalysisProfile::Legacy : analysis::AnalysisProfile::Electronic,
            static_cast<double>(analysisMinBpm()), static_cast<double>(analysisMaxBpm()), engine};
}

void SettingsManager::shutdown()
{
    if (m_syncTimer)
        m_syncTimer->stop();
    cancelBeatThisFullDownload();
    flushToDisk();
    appProperties.closeFiles();
}

QString SettingsManager::previousRunWarningMessage() const
{
    return m_previousRunUnclean
        ? QStringLiteral("BrockDJ did not shut down cleanly last time. Your library was reopened on startup; please check your recent changes if anything looks off.")
        : QString();
}

void SettingsManager::markCleanShutdown()
{
    if (auto* settings = userSettings(*this); settings != nullptr) {
        settings->setValue("App/CleanShutdown", true);
        settings->setValue("App/LastCleanShutdown", juce::Time::getCurrentTime().toString(true, true));
        persistSettings();
    }
}

juce::PropertiesFile* SettingsManager::getUserSettingsOrNull()
{
    return appProperties.getUserSettings();
}

QString SettingsManager::getConfigDirectoryPath() const
{
    const auto* userSettings = const_cast<SettingsManager*>(this)->getUserSettingsOrNull();
    if (userSettings == nullptr)
        return QString();

    return QString::fromUtf8(userSettings->getFile().getParentDirectory().getFullPathName().toRawUTF8());
}

QString SettingsManager::getMappingsDirectoryPath() const
{
    const QString configDir = getConfigDirectoryPath();
    if (configDir.isEmpty())
        return QString();
    return QDir(configDir).filePath("mappings");
}

void SettingsManager::ensureMappingsDirectoryExists() const
{
    const QString mappingsDir = getMappingsDirectoryPath();
    if (mappingsDir.isEmpty())
        return;

    QDir dir(mappingsDir);
    if (!dir.exists() && !dir.mkpath(".")) {
        qWarning() << "SettingsManager: Could not create mappings folder:" << mappingsDir;
    }
}

QString SettingsManager::getMidiInputIdentifier() const
{
    return readStringSetting(*this, "Midi/InputIdentifier");
}

void SettingsManager::setMidiInputIdentifier(const QString& identifier)
{
    writeSetting(*this, "Midi/InputIdentifier", juce::String::fromUTF8(identifier.toUtf8().constData()));
}

QString SettingsManager::getMidiOutputIdentifier() const
{
    return readStringSetting(*this, "Midi/OutputIdentifier");
}

void SettingsManager::setMidiOutputIdentifier(const QString& identifier)
{
    writeSetting(*this, "Midi/OutputIdentifier", juce::String::fromUTF8(identifier.toUtf8().constData()));
}

QString SettingsManager::getSelectedController() const
{
    return readStringSetting(*this, "Midi/SelectedController");
}

void SettingsManager::setSelectedController(const QString& controllerName)
{
    writeSetting(*this, "Midi/SelectedController", juce::String::fromUTF8(controllerName.toUtf8().constData()));
}

QString SettingsManager::getSelectedMappingFile() const
{
    return readStringSetting(*this, "Midi/SelectedMappingFile");
}

void SettingsManager::setSelectedMappingFile(const QString& mappingFileName)
{
    writeSetting(*this, "Midi/SelectedMappingFile", juce::String::fromUTF8(mappingFileName.toUtf8().constData()));
}

QString SettingsManager::getAudioDeviceType() const
{
    return readStringSetting(*this, "Audio/DeviceType");
}

void SettingsManager::setAudioDeviceType(const QString& deviceType)
{
    writeSetting(*this, "Audio/DeviceType", juce::String::fromUTF8(deviceType.toUtf8().constData()));
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioOutputDevice() const
{
    return readStringSetting(*this, "Audio/OutputDevice");
}

void SettingsManager::setAudioOutputDevice(const QString& deviceName)
{
    writeSetting(*this, "Audio/OutputDevice", juce::String::fromUTF8(deviceName.toUtf8().constData()));
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioMasterDeviceType() const
{
    const auto value = readStringSetting(*this, "Audio/Master/DeviceType");
    return value.isEmpty() ? getAudioDeviceType() : value;
}

void SettingsManager::setAudioMasterDeviceType(const QString& deviceType)
{
    writeSetting(*this, "Audio/Master/DeviceType", juce::String::fromUTF8(deviceType.toUtf8().constData()));
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioMasterOutputDevice() const
{
    const auto value = readStringSetting(*this, "Audio/Master/OutputDevice");
    return value.isEmpty() ? getAudioOutputDevice() : value;
}

void SettingsManager::setAudioMasterOutputDevice(const QString& deviceName)
{
    writeSetting(*this, "Audio/Master/OutputDevice", juce::String::fromUTF8(deviceName.toUtf8().constData()));
    emit audioSettingsChanged();
}

int SettingsManager::getAudioMasterFirstChannel() const
{
    const int value = readIntSetting(*this, "Audio/Master/FirstChannel", 1);
    return normalizeMasterFirstChannelForOutput(getAudioMasterOutputDevice(), value);
}

void SettingsManager::setAudioMasterFirstChannel(int firstChannel)
{
    const int clamped = firstChannel == -1 ? -1 : std::clamp(firstChannel, 1, 127);
    writeSetting(*this, "Audio/Master/FirstChannel", clamped);
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioHeadphonesDeviceType() const
{
    return readStringSetting(*this, "Audio/Headphones/DeviceType");
}

void SettingsManager::setAudioHeadphonesDeviceType(const QString& deviceType)
{
    writeSetting(*this, "Audio/Headphones/DeviceType", juce::String::fromUTF8(deviceType.toUtf8().constData()));
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioHeadphonesOutputDevice() const
{
    return readStringSetting(*this, "Audio/Headphones/OutputDevice");
}

void SettingsManager::setAudioHeadphonesOutputDevice(const QString& deviceName)
{
    writeSetting(*this, "Audio/Headphones/OutputDevice", juce::String::fromUTF8(deviceName.toUtf8().constData()));
    emit audioSettingsChanged();
}

int SettingsManager::getAudioHeadphonesFirstChannel() const
{
    const int value = readIntSetting(*this, "Audio/Headphones/FirstChannel", -1);
    return value == -1 ? -1 : std::clamp(value, 1, 127);
}

void SettingsManager::setAudioHeadphonesFirstChannel(int firstChannel)
{
    const int clamped = firstChannel == -1 ? -1 : std::clamp(firstChannel, 1, 127);
    writeSetting(*this, "Audio/Headphones/FirstChannel", clamped);
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioBoothDeviceType() const
{
    return readStringSetting(*this, "Audio/Booth/DeviceType");
}

void SettingsManager::setAudioBoothDeviceType(const QString& deviceType)
{
    writeSetting(*this, "Audio/Booth/DeviceType", juce::String::fromUTF8(deviceType.toUtf8().constData()));
    emit audioSettingsChanged();
}

QString SettingsManager::getAudioBoothOutputDevice() const
{
    return readStringSetting(*this, "Audio/Booth/OutputDevice");
}

void SettingsManager::setAudioBoothOutputDevice(const QString& deviceName)
{
    writeSetting(*this, "Audio/Booth/OutputDevice", juce::String::fromUTF8(deviceName.toUtf8().constData()));
    emit audioSettingsChanged();
}

int SettingsManager::getAudioBoothFirstChannel() const
{
    const int value = readIntSetting(*this, "Audio/Booth/FirstChannel", -1);
    return value == -1 ? -1 : std::clamp(value, 1, 127);
}

void SettingsManager::setAudioBoothFirstChannel(int firstChannel)
{
    const int clamped = firstChannel == -1 ? -1 : std::clamp(firstChannel, 1, 127);
    writeSetting(*this, "Audio/Booth/FirstChannel", clamped);
    emit audioSettingsChanged();
}

QStringList SettingsManager::getAvailableAudioDeviceTypes() const
{
    return m_audioDeviceService ? m_audioDeviceService->availableDeviceTypes() : QStringList{};
}

QStringList SettingsManager::getAvailableAudioOutputDevices(const QString& deviceType) const
{
    if (!m_audioDeviceService)
        return { QStringLiteral("None") };

    QStringList preferredDevices;
    const auto appendForMatchingType = [&preferredDevices, &deviceType](const QString& savedType,
                                                                        const QString& savedDevice) {
        if ((savedType.isEmpty()
             || savedType.trimmed().compare(deviceType.trimmed(), Qt::CaseInsensitive) == 0)
            && !savedDevice.trimmed().isEmpty()) {
            preferredDevices.push_back(savedDevice);
        }
    };
    appendForMatchingType(getAudioMasterDeviceType(), getAudioMasterOutputDevice());
    appendForMatchingType(getAudioHeadphonesDeviceType(), getAudioHeadphonesOutputDevice());
    appendForMatchingType(getAudioBoothDeviceType(), getAudioBoothOutputDevice());

    return mergePreferredOutputDevices(
        m_audioDeviceService->availableOutputDevices(deviceType), preferredDevices);
}

bool SettingsManager::hasAvailableAudioOutputDevices(const QString& deviceType) const
{
    return m_audioDeviceService
        && m_audioDeviceService->hasAvailableOutputDevices(deviceType);
}

void SettingsManager::refreshAudioDeviceLists()
{
    if (m_audioDeviceService)
        m_audioDeviceService->refreshDeviceLists();
}

void SettingsManager::setAudioConfiguration(const QString& deviceType,
                                            const QString& masterOutputDevice,
                                            int masterFirstChannel,
                                            const QString& headphonesOutputDevice,
                                            int headphonesFirstChannel,
                                            const QString& boothOutputDevice,
                                            int boothFirstChannel,
                                            int sampleRate,
                                            int bufferSize)
{
    auto* settings = userSettings(*this);
    if (settings == nullptr)
        return;

    const auto asJuce = [](const QString& value) {
        return juce::String::fromUTF8(value.trimmed().toUtf8().constData());
    };
    const auto clampChannel = [](int channel) {
        return channel == -1 ? -1 : std::clamp(channel, 1, 127);
    };

    const juce::String type = asJuce(deviceType);
    settings->setValue("Audio/DeviceType", type);
    settings->setValue("Audio/OutputDevice", asJuce(masterOutputDevice));
    settings->setValue("Audio/Master/DeviceType", type);
    settings->setValue("Audio/Master/OutputDevice", asJuce(masterOutputDevice));
    settings->setValue("Audio/Master/FirstChannel",
                       normalizeMasterFirstChannelForOutput(masterOutputDevice, masterFirstChannel));
    settings->setValue("Audio/Headphones/DeviceType", type);
    settings->setValue("Audio/Headphones/OutputDevice", asJuce(headphonesOutputDevice));
    settings->setValue("Audio/Headphones/FirstChannel", clampChannel(headphonesFirstChannel));
    settings->setValue("Audio/Booth/DeviceType", type);
    settings->setValue("Audio/Booth/OutputDevice", asJuce(boothOutputDevice));
    settings->setValue("Audio/Booth/FirstChannel", clampChannel(boothFirstChannel));
    settings->setValue("Audio/SampleRate", std::clamp(sampleRate, 8000, 384000));
    settings->setValue("Audio/BufferSize", std::clamp(bufferSize, 64, 4096));
    persistSettings();
    emit audioSettingsChanged();
}

void SettingsManager::persistActiveAudioConfiguration(const QString& deviceType,
                                                      const QString& outputDevice,
                                                      int sampleRate,
                                                      int bufferSize)
{
    const QString canonicalType = deviceType.trimmed();
    const QString canonicalOutput = outputDevice.trimmed();
    if (canonicalType.isEmpty() || canonicalOutput.isEmpty() || sampleRate <= 0 || bufferSize <= 0)
        return;

    auto* settings = userSettings(*this);
    if (settings == nullptr)
        return;

    const juce::String type = juce::String::fromUTF8(canonicalType.toUtf8().constData());
    const juce::String output = juce::String::fromUTF8(canonicalOutput.toUtf8().constData());
    const int normalizedRate = std::clamp(sampleRate, 8000, 384000);
    const int normalizedBuffer = std::clamp(bufferSize, 64, 4096);
    const bool unchanged = getAudioMasterDeviceType() == canonicalType
        && getAudioMasterOutputDevice() == canonicalOutput
        && getAudioSampleRate() == normalizedRate
        && getAudioBufferSize() == normalizedBuffer;
    if (unchanged)
        return;

    settings->setValue("Audio/DeviceType", type);
    settings->setValue("Audio/OutputDevice", output);
    settings->setValue("Audio/Master/DeviceType", type);
    settings->setValue("Audio/Master/OutputDevice", output);
    settings->setValue("Audio/SampleRate", normalizedRate);
    settings->setValue("Audio/BufferSize", normalizedBuffer);
    persistSettings();
    emit audioSettingsChanged();
}

void SettingsManager::setAudioDeviceService(AudioDeviceService* service)
{
    if (m_audioDeviceService == service)
        return;
    if (m_audioDeviceService)
        disconnect(m_audioDeviceService, nullptr, this, nullptr);
    m_audioDeviceService = service;
    if (service) {
        connect(service, &AudioDeviceService::configurationChanged,
                this, &SettingsManager::activeAudioSetupChanged);
        connect(service, &AudioDeviceService::deviceListChanged,
                this, &SettingsManager::activeAudioSetupChanged);
        connect(service, &QObject::destroyed, this, &SettingsManager::activeAudioSetupChanged);
    }
    applyMicrophoneSettings();
    emit activeAudioSetupChanged();
}

QVariantMap SettingsManager::activeAudioSetup() const
{
    const auto* service = m_audioDeviceService.data();
    auto* device = service ? service->manager().getCurrentAudioDevice() : nullptr;
    if (!device || !device->isOpen())
        return {{QStringLiteral("open"), false}};

    const auto routing = service->outputRouting();
    const auto inputChannels = device->getActiveInputChannels();
    const auto names = device->getInputChannelNames();
    QStringList activeInputs;
    for (int channel = inputChannels.findNextSetBit(0); channel >= 0;
         channel = inputChannels.findNextSetBit(channel + 1)) {
        activeInputs.append(channel < names.size()
            ? QString::fromUtf8(names[channel].toRawUTF8()) : QString::number(channel + 1));
    }
    return {
        {QStringLiteral("open"), true},
        {QStringLiteral("backend"), QString::fromUtf8(device->getTypeName().toRawUTF8())},
        {QStringLiteral("device"), service->currentOutputDevice()},
        {QStringLiteral("sampleRate"), service->currentSampleRate()},
        {QStringLiteral("bufferSize"), service->currentBufferSize()},
        {QStringLiteral("master"), routing.masterFirstChannel},
        {QStringLiteral("headphones"), routing.headphonesFirstChannel},
        {QStringLiteral("booth"), routing.boothFirstChannel},
        {QStringLiteral("inputs"), activeInputs.join(QStringLiteral(", "))}
    };
}


float SettingsManager::microphonePeak() const
{
    return AudioEngine::microphonePeak();
}

void SettingsManager::applyMicrophoneSettings()
{
    if (m_audioDeviceService)
        m_audioDeviceService->setMicrophoneChannel(std::clamp(getUiState("micChannel", "0").toInt(), 0, 64));
    AudioEngine::setMicrophone(
        std::clamp(getUiState("micGain", "100").toInt(), 0, 400) / 100.0f,
        getUiState("micMute", "1") != "0", getUiState("micTalkover", "0") == "1",
        getUiState("micBooth", "0") == "1", getUiState("micRecording", "0") == "1");
}

int SettingsManager::getAudioSampleRate() const
{
    const int value = readIntSetting(*this, "Audio/SampleRate", 44100);
    return value > 0 ? value : 44100;
}

void SettingsManager::setAudioSampleRate(int sampleRate)
{
    sampleRate = std::clamp(sampleRate, 8000, 384000);

    writeSetting(*this, "Audio/SampleRate", sampleRate);
    emit audioSettingsChanged();
}

int SettingsManager::getAudioBufferSize() const
{
    const int value = readIntSetting(*this, "Audio/BufferSize", 512);
    return std::clamp(value, 64, 4096);
}

void SettingsManager::setAudioBufferSize(int bufferSize)
{
    bufferSize = std::clamp(bufferSize, 64, 4096);

    writeSetting(*this, "Audio/BufferSize", bufferSize);
    emit audioSettingsChanged();
}

bool SettingsManager::flx10ControllerSupportEnabled() const
{
    return readBoolSetting(*this, "Controllers/DDJFLX10/Enabled", false);
}

void SettingsManager::setFlx10ControllerSupportEnabled(bool enabled)
{
    if (readBoolSetting(*this, "Controllers/DDJFLX10/Enabled", false) == enabled)
        return;

    writeSetting(*this, "Controllers/DDJFLX10/Enabled", enabled);
    emit controllerSettingsChanged();
}

bool SettingsManager::flx10DisplayOnly() const
{
    return readBoolSetting(*this, "Controllers/DDJFLX10/DisplayOnly", false);
}

void SettingsManager::setFlx10DisplayOnly(bool enabled)
{
    if (flx10DisplayOnly() == enabled)
        return;
    writeSetting(*this, "Controllers/DDJFLX10/DisplayOnly", enabled);
    emit controllerSettingsChanged();
}

int SettingsManager::flx10HostUsbPort() const
{
    return std::clamp(readIntSetting(*this, "Controllers/DDJFLX10/HostUsbPort", 0), 0, 2);
}

void SettingsManager::setFlx10HostUsbPort(int port)
{
    port = std::clamp(port, 0, 2);
    if (flx10HostUsbPort() == port)
        return;

    writeSetting(*this, "Controllers/DDJFLX10/HostUsbPort", port);
    emit controllerSettingsChanged();
}

bool SettingsManager::tightDoubleSync() const
{
    return getUiState(QStringLiteral("tightDoubleSync"), QStringLiteral("0")) == QLatin1String("1");
}

void SettingsManager::setTightDoubleSync(bool enabled)
{
    const QString value = enabled ? QStringLiteral("1") : QStringLiteral("0");
    if (getUiState(QStringLiteral("tightDoubleSync"), QStringLiteral("0")) == value)
        return;

    setUiState(QStringLiteral("tightDoubleSync"), value);
    emit tightDoubleSyncChanged();
}

bool SettingsManager::instantDoubles() const
{
    return getUiState(QStringLiteral("instantDoubles"), QStringLiteral("0")) == QLatin1String("1");
}

void SettingsManager::setInstantDoubles(bool enabled)
{
    const QString value = enabled ? QStringLiteral("1") : QStringLiteral("0");
    if (getUiState(QStringLiteral("instantDoubles"), QStringLiteral("0")) == value)
        return;

    setUiState(QStringLiteral("instantDoubles"), value);
    emit instantDoublesChanged();
}

bool SettingsManager::stemsEnabled() const
{
    return getUiState(QStringLiteral("stemsEnabled"), QStringLiteral("1")) == QLatin1String("1");
}

void SettingsManager::setStemsEnabled(bool enabled)
{
    const QString value = enabled ? QStringLiteral("1") : QStringLiteral("0");
    if (getUiState(QStringLiteral("stemsEnabled"), QStringLiteral("1")) == value)
        return;
    setUiState(QStringLiteral("stemsEnabled"), value);
    emit stemsEnabledChanged();
}

bool SettingsManager::stemsGpuAcceleration() const
{
    return getUiState(QStringLiteral("stemsGpuAcceleration"), QStringLiteral("1")) == QLatin1String("1");
}

void SettingsManager::setStemsGpuAcceleration(bool enabled)
{
    const QString value = enabled ? QStringLiteral("1") : QStringLiteral("0");
    if (getUiState(QStringLiteral("stemsGpuAcceleration"), QStringLiteral("1")) == value)
        return;
    setUiState(QStringLiteral("stemsGpuAcceleration"), value);
    emit stemsGpuAccelerationChanged();
}

QString SettingsManager::timeStretchBackend() const
{
    const auto backend = readStringSetting(*this, "Audio/TimeStretchBackend", "signalsmith").trimmed().toLower();
    return backend == QLatin1String("rubberband") ? QStringLiteral("rubberband")
                                                   : QStringLiteral("signalsmith");
}

bool SettingsManager::soundColorAdjustEnabled() const
{
    return getUiState(QStringLiteral("soundColorAdjustEnabled"), QStringLiteral("1")) == QLatin1String("1");
}

void SettingsManager::setSoundColorAdjustEnabled(bool enabled)
{
    if (soundColorAdjustEnabled() == enabled)
        return;
    setUiState(QStringLiteral("soundColorAdjustEnabled"), enabled ? QStringLiteral("1") : QStringLiteral("0"));
    emit soundColorAdjustEnabledChanged();
}

QVariantMap SettingsManager::linkDisplay() const
{
    QVariantMap options;
    for (const auto& key : {QStringLiteral("overview"), QStringLiteral("color"),
                            QStringLiteral("playhead"), QStringLiteral("key")}) {
        const int index = getUiState("linkDisplay/" + key, "0").toInt();
        options.insert(key, index >= 0 && index <= (key == "color" ? 2 : 1) ? index : 0);
    }
    return options;
}

void SettingsManager::setLinkDisplayOption(const QString& key, int index)
{
    const auto options = linkDisplay();
    if (!options.contains(key) || index < 0 || index > (key == "color" ? 2 : 1)
        || options.value(key).toInt() == index)
        return;
    setUiState("linkDisplay/" + key, QString::number(index));
    emit linkDisplayChanged();
}

int SettingsManager::waveformRenderStyle() const
{
    // 0 is the compatible spectral RGB default.  Keep this UI preference out
    // of TrackData/cache identity: it changes only render-cache keys.
    return std::clamp(readIntSetting(*this, "Waveform/RenderStyle", 0), 0, 2);
}

void SettingsManager::setWaveformRenderStyle(int style)
{
    const int normalized = std::clamp(style, 0, 2);
    if (waveformRenderStyle() == normalized)
        return;
    writeSetting(*this, "Waveform/RenderStyle", normalized);
    emit waveformRenderStyleChanged();
}

double SettingsManager::waveformPlayheadPosition() const
{
    return waveform_render::validatedPlayheadPosition(
        readDoubleSetting(*this, "Waveform/PlayheadPosition", 0.5));
}

void SettingsManager::setWaveformPlayheadPosition(double position)
{
    const double normalized = waveform_render::validatedPlayheadPosition(position);
    if (qFuzzyCompare(waveformPlayheadPosition(), normalized))
        return;
    writeSetting(*this, "Waveform/PlayheadPosition", normalized);
    emit waveformPlayheadPositionChanged();
}

void SettingsManager::setTimeStretchBackend(const QString& backend)
{
    const QString normalized = backend.trimmed().compare(QLatin1String("rubberband"), Qt::CaseInsensitive) == 0
        ? QStringLiteral("rubberband") : QStringLiteral("signalsmith");
    if (timeStretchBackend() == normalized)
        return;
    writeSetting(*this, "Audio/TimeStretchBackend",
                 juce::String(normalized.toUtf8().constData()));
    emit timeStretchBackendChanged();
}

QString SettingsManager::getUiState(const QString& key, const QString& fallback) const
{
    const auto* settings = userSettings(*this);
    if (settings == nullptr)
        return fallback;

    const juce::String storageKey = juce::String("UI/") + juce::String(key.toUtf8().constData());
    if (!settings->containsKey(storageKey))
        return fallback;

    return QString::fromUtf8(settings->getValue(storageKey).toRawUTF8());
}

void SettingsManager::setUiState(const QString& key, const QString& value)
{
    auto* settings = userSettings(*this);
    if (settings == nullptr)
        return;

    const juce::String storageKey = juce::String("UI/") + juce::String(key.toUtf8().constData());
    if (settings->getValue(storageKey) == juce::String(value.toUtf8().constData()))
        return;

    settings->setValue(storageKey, juce::String(value.toUtf8().constData()));
    persistSettings();
    noteSettingWritten(QStringLiteral("UI/") + key);
    if (key == "localRbEnabled" || key == "localRbAutoRefresh" || key == "localRbPath"
        || key == "localRbFrom" || key == "localRbTo")
        emit localRbSettingsChanged();
}

void SettingsManager::flushToDisk()
{
    auto* userSettings = getUserSettingsOrNull();
    if (userSettings == nullptr)
        return;

    persistSettings();
}

double SettingsManager::getCrossfaderPosition() const
{
    return std::clamp(readDoubleSetting(*this, "Crossfader/Position", 0.0), -1.0, 1.0);
}

void SettingsManager::setCrossfaderPosition(double position)
{
    const double clamped = std::clamp(position, -1.0, 1.0);
    if (std::abs(getCrossfaderPosition() - clamped) < 0.0001)
        return;

    writeSetting(*this, "Crossfader/Position", clamped);
    emit crossfaderSettingsChanged();
}

int SettingsManager::crossfaderEffect() const
{
    const int effect = readIntSetting(*this, "Crossfader/Effect", 0);
    return effect >= 0 && effect <= 2 ? effect : 0;
}

void SettingsManager::setCrossfaderEffect(int effect)
{
    if (effect < 0 || effect > 2) {
        qWarning() << "Invalid crossfader effect:" << effect;
        return;
    }
    if (effect != crossfaderEffect()) {
        writeSetting(*this, "Crossfader/Effect", effect);
        emit crossfaderEffectChanged();
    }
}

double SettingsManager::crossfaderEffectAmount() const
{
    const double amount = readDoubleSetting(*this, "Crossfader/EffectAmount", 1.0);
    return std::isfinite(amount) ? std::clamp(amount, 0.0, 1.0) : 1.0;
}

void SettingsManager::setCrossfaderEffectAmount(double amount)
{
    if (!std::isfinite(amount)) {
        qWarning() << "Invalid crossfader effect amount:" << amount;
        return;
    }
    amount = std::clamp(amount, 0.0, 1.0);
    if (amount != crossfaderEffectAmount()) {
        writeSetting(*this, "Crossfader/EffectAmount", amount);
        emit crossfaderEffectChanged();
    }
}

double SettingsManager::getCrossfaderSharpness() const
{
    return std::clamp(readDoubleSetting(*this, "Crossfader/Sharpness", 0.0), 0.0, 1.0);
}

void SettingsManager::setCrossfaderSharpness(double sharpness)
{
    const double clamped = std::clamp(sharpness, 0.0, 1.0);
    if (std::abs(getCrossfaderSharpness() - clamped) < 0.0001)
        return;

    writeSetting(*this, "Crossfader/Sharpness", clamped);
    emit crossfaderSettingsChanged();
}

QString SettingsManager::getCrossfaderCurveMode() const
{
    return normalizeCrossfaderCurveMode(readStringSetting(*this, "Crossfader/CurveMode", "exponential"));
}

void SettingsManager::setCrossfaderCurveMode(const QString& mode)
{
    const QString normalized = normalizeCrossfaderCurveMode(mode);
    if (getCrossfaderCurveMode() == normalized)
        return;

    writeSetting(*this, "Crossfader/CurveMode", normalized.toUtf8().constData());
    emit crossfaderSettingsChanged();
}

QString SettingsManager::getCrossfaderAssignA() const
{
    return normalizeCrossfaderAssign(readStringSetting(*this, "Crossfader/AssignA", "A"));
}

void SettingsManager::setCrossfaderAssignA(const QString& assign)
{
    const QString normalized = normalizeCrossfaderAssign(assign);
    if (getCrossfaderAssignA() == normalized)
        return;

    writeSetting(*this, "Crossfader/AssignA", normalized.toUtf8().constData());
    emit crossfaderSettingsChanged();
}

QString SettingsManager::getCrossfaderAssignB() const
{
    return normalizeCrossfaderAssign(readStringSetting(*this, "Crossfader/AssignB", "B"));
}

void SettingsManager::setCrossfaderAssignB(const QString& assign)
{
    const QString normalized = normalizeCrossfaderAssign(assign);
    if (getCrossfaderAssignB() == normalized)
        return;

    writeSetting(*this, "Crossfader/AssignB", normalized.toUtf8().constData());
    emit crossfaderSettingsChanged();
}

QString SettingsManager::getCrossfaderAssignC() const
{
    return normalizeCrossfaderAssign(readStringSetting(*this, "Crossfader/AssignC", "A"));
}

void SettingsManager::setCrossfaderAssignC(const QString& assign)
{
    const QString normalized = normalizeCrossfaderAssign(assign);
    if (getCrossfaderAssignC() == normalized)
        return;

    writeSetting(*this, "Crossfader/AssignC", normalized.toUtf8().constData());
    emit crossfaderSettingsChanged();
}

QString SettingsManager::getCrossfaderAssignD() const
{
    return normalizeCrossfaderAssign(readStringSetting(*this, "Crossfader/AssignD", "B"));
}

void SettingsManager::setCrossfaderAssignD(const QString& assign)
{
    const QString normalized = normalizeCrossfaderAssign(assign);
    if (getCrossfaderAssignD() == normalized)
        return;

    writeSetting(*this, "Crossfader/AssignD", normalized.toUtf8().constData());
    emit crossfaderSettingsChanged();
}

AppConfig::AppConfig(QObject* parent)
    : QObject(parent)
{
}

void AppConfig::init(const QString& configDirectoryPath)
{
    m_filePath = QDir(configDirectoryPath).filePath("app_config.xml");
    load();
    qDebug() << "[AppConfig] initialized, path=" << m_filePath
             << "firstRunCompleted=" << m_firstRunCompleted;
}

void AppConfig::completeFirstRun(bool persist)
{
    if (m_firstRunCompleted)
        return;

    m_firstRunCompleted = true;
    if (persist)
        save();
    emit firstRunCompletedChanged();
}

void AppConfig::load()
{
    m_firstRunCompleted = false;

    QFile file(m_filePath);
    if (!file.exists() || !file.open(QIODevice::ReadOnly | QIODevice::Text))
        return;

    QXmlStreamReader xml(&file);
    while (!xml.atEnd()) {
        xml.readNext();
        if (xml.isStartElement()
            && xml.name().toString() == QStringLiteral("FirstRun")) {
            m_firstRunCompleted =
                xml.attributes().value("completed").toString()
                == QStringLiteral("1");
        }
    }
}

void AppConfig::save()
{
    QSaveFile file(m_filePath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
        qWarning() << "[AppConfig] Could not write to" << m_filePath;
        return;
    }

    QXmlStreamWriter xml(&file);
    xml.setAutoFormatting(true);
    xml.writeStartDocument();
    xml.writeStartElement("BrockDJ_AppConfig");
    xml.writeAttribute("version", "1");
    xml.writeStartElement("FirstRun");
    xml.writeAttribute("completed", m_firstRunCompleted ? "1" : "0");
    xml.writeEndElement();
    xml.writeEndElement();
    xml.writeEndDocument();

    if (!file.commit()) {
        qWarning() << "[AppConfig] Could not commit" << m_filePath;
        return;
    }

    qDebug() << "[AppConfig] Saved to" << m_filePath;
}

UiScaleController::UiScaleController(
    SettingsManager* settings,
    QObject* parent)
    : QObject(parent), m_settings(settings)
{
    if (!m_settings)
        return;

    bool ok = false;
    const double stored = m_settings
        ->getUiState(QString::fromLatin1(kUiScaleSettingKey),
                     QStringLiteral("1.0"))
        .toDouble(&ok);
    m_scale = ok ? validatedScale(stored) : 1.0;
}

int UiScaleController::percent() const noexcept
{
    return static_cast<int>(std::lround(m_scale * 100.0));
}

void UiScaleController::setScale(double value)
{
    const double next = validatedScale(value);
    if (qFuzzyCompare(m_scale, next))
        return;
    m_scale = next;
    persist();
    emit scaleChanged();
}

void UiScaleController::increase()
{
    setScale(increasedScale(m_scale));
}

void UiScaleController::decrease()
{
    setScale(decreasedScale(m_scale));
}

void UiScaleController::reset()
{
    setScale(1.0);
}

void UiScaleController::persist()
{
    if (m_settings) {
        m_settings->setUiState(
            QString::fromLatin1(kUiScaleSettingKey),
            QString::number(m_scale, 'f', 2));
    }
}

WaveformZoomController::WaveformZoomController(
    SettingsManager* settings,
    QObject* parent)
    : QObject(parent), m_settings(settings)
{
    if (!m_settings)
        return;

    bool ok = false;
    const double stored = m_settings
        ->getUiState(QString::fromLatin1(kWaveformZoomSettingKey),
                     QString::number(kDefault))
        .toDouble(&ok);
    m_zoom = ok ? validatedZoom(stored) : kDefault;
}

void WaveformZoomController::setZoom(double value)
{
    applyZoom(value, true);
}

void WaveformZoomController::previewZoom(double value)
{
    applyZoom(value, false);
}

void WaveformZoomController::commitZoom()
{
    persist();
}

void WaveformZoomController::applyZoom(double value, bool save)
{
    const double next = validatedZoom(value);
    if (qFuzzyCompare(m_zoom, next))
        return;
    m_zoom = next;
    if (save)
        persist();
    emit zoomChanged();
}

void WaveformZoomController::zoomIn()
{
    setZoom(increasedZoom(m_zoom));
}

void WaveformZoomController::zoomOut()
{
    setZoom(decreasedZoom(m_zoom));
}

void WaveformZoomController::reset()
{
    setZoom(kDefault);
}

void WaveformZoomController::persist()
{
    if (m_settings) {
        m_settings->setUiState(
            QString::fromLatin1(kWaveformZoomSettingKey),
            QString::number(m_zoom, 'g', 12));
    }
}

int SettingsManager::autoCueThresholdDb() const
{ return std::clamp(getUiState("autoCueThresholdDb", "-60").toInt(), -80, -20); }
int SettingsManager::endWarningSeconds() const
{ return std::clamp(getUiState("endWarningSeconds", "30").toInt(), 0, 120); }
void SettingsManager::setAutoCueThresholdDb(int value)
{ setUiState("autoCueThresholdDb", QString::number(std::clamp(value, -80, -20))); emit liveSettingsChanged(); }
void SettingsManager::setEndWarningSeconds(int value)
{ setUiState("endWarningSeconds", QString::number(std::clamp(value, 0, 120))); emit liveSettingsChanged(); }

bool SettingsManager::usbLibraryReadEnabled() const
{
    return getUiState("usbLibraryReadEnabled", "1") == "1";
}
void SettingsManager::setUsbLibraryReadEnabled(bool enabled)
{
    if (usbLibraryReadEnabled() == enabled) return;
    setUiState("usbLibraryReadEnabled", enabled ? "1" : "0");
    if (!enabled) setUiState("usbLibraryWriteEnabled", "0");
    emit usbSettingsChanged();
}
bool SettingsManager::usbLibraryWriteEnabled() const
{
    return usbLibraryReadEnabled() && getUiState("usbLibraryWriteEnabled", "0") == "1";
}
void SettingsManager::setUsbLibraryWriteEnabled(bool enabled)
{
    enabled = enabled && usbLibraryReadEnabled();
    if (usbLibraryWriteEnabled() == enabled) return;
    setUiState("usbLibraryWriteEnabled", enabled ? "1" : "0");
    emit usbSettingsChanged();
}

// ---- Per-instance state -------------------------------------------------

void SettingsManager::claimInstance()
{
    const QString dir = getConfigDirectoryPath();
    if (dir.isEmpty())
        return;
    // The lowest free number; a lock left by a crashed process is detected as stale.
    for (int index = 1; index <= 16; ++index) {
        auto lock = std::make_unique<QLockFile>(dir + QStringLiteral("/instance-%1.lock").arg(index));
        lock->setStaleLockTime(0);
        if (lock->tryLock(0)) {
            m_instanceLock = std::move(lock);
            m_instanceIndex = index;
            m_instanceFile = dir + QStringLiteral("/instance-%1.ini").arg(index);
            return;
        }
    }
    m_instanceIndex = 17; // absurd number of windows: keep state in memory only
}

QString SettingsManager::getInstanceState(const QString& key, const QString& fallback) const
{
    if (!m_instanceFile.isEmpty()) {
        QSettings file(m_instanceFile, QSettings::IniFormat);
        if (file.contains(key))
            return file.value(key).toString();
    }
    // The first window inherits what was saved before windows had their own
    // state; later windows start from the defaults so they never copy a role.
    return m_instanceIndex == 1 ? getUiState(key, fallback) : fallback;
}

void SettingsManager::setInstanceState(const QString& key, const QString& value)
{
    if (m_instanceFile.isEmpty())
        return;
    QSettings file(m_instanceFile, QSettings::IniFormat);
    if (file.contains(key) && file.value(key).toString() == value)
        return;
    file.setValue(key, value);
    file.sync();
}

// ---- Shared settings file with several running instances ---------------

namespace {
bool isInstanceLocalSetting(const juce::String& key)
{
    return key.startsWithIgnoreCase("Audio/") || key.startsWithIgnoreCase("Midi/")
        || key.startsWithIgnoreCase("Controllers/") || key.startsWithIgnoreCase("App/");
}
}

// The second and later windows keep audio/MIDI/controller choices and the
// clean-shutdown flag to themselves; the first window owns the shared copy.
void SettingsManager::seedInstanceLocalSettings()
{
    auto* settings = getUserSettingsOrNull();
    if (settings == nullptr || m_instanceIndex <= 1 || m_instanceFile.isEmpty())
        return;
    const auto keys = settings->getAllProperties().getAllKeys();
    for (const auto& key : keys)
        if (key.startsWithIgnoreCase("App/"))
            settings->removeValue(key);
    QSettings file(m_instanceFile, QSettings::IniFormat);
    file.beginGroup(QStringLiteral("settings"));
    for (const QString& key : file.allKeys())
        settings->setValue(juce::String(key.toUtf8().constData()),
                           juce::String(file.value(key).toString().toUtf8().constData()));
}

void SettingsManager::persistSettings()
{
    auto* settings = getUserSettingsOrNull();
    if (settings == nullptr)
        return;
    const juce::File file = settings->getFile();
    const bool localOnly = m_instanceIndex > 1;

    juce::PropertiesFile::Options diskOptions;
    diskOptions.storageFormat = juce::PropertiesFile::storeAsXML;
    diskOptions.ignoreCaseOfKeyNames = true;
    diskOptions.millisecondsBeforeSaving = -1;
    juce::PropertiesFile disk(file, diskOptions);

    const juce::StringPairArray mine = settings->getAllProperties();
    // Our own edits: keys that differ from what we last read from or wrote to the file.
    const auto changedByUs = [&](const juce::String& key) {
        return !m_syncedSnapshot.containsKey(key) || m_syncedSnapshot[key] != mine[key];
    };

    // 1. The file as a whole: start from what is on disk, lay our edits over it.
    for (const auto& key : mine.getAllKeys()) {
        if (localOnly && isInstanceLocalSetting(key))
            continue;
        if (changedByUs(key))
            disk.setValue(key, mine[key]);
    }
    for (const auto& key : m_syncedSnapshot.getAllKeys())
        if (!mine.containsKey(key) && !(localOnly && isInstanceLocalSetting(key)))
            disk.removeValue(key);
    disk.save();

    // 2. Changes other instances made (and we did not) come into memory.
    bool tookOutsideChange = false;
    for (const auto& key : disk.getAllProperties().getAllKeys()) {
        if (localOnly && isInstanceLocalSetting(key))
            continue;
        if (!changedByUs(key) && mine[key] != disk.getValue(key)) {
            settings->setValue(key, disk.getValue(key));
            tookOutsideChange = true;
        }
        else if (!mine.containsKey(key))
            settings->setValue(key, disk.getValue(key));
    }

    // 3. This instance's own audio/MIDI/controller choices live next to it.
    if (localOnly && !m_instanceFile.isEmpty()) {
        QSettings local(m_instanceFile, QSettings::IniFormat);
        local.beginGroup(QStringLiteral("settings"));
        local.remove(QString());
        for (const auto& key : settings->getAllProperties().getAllKeys())
            if (isInstanceLocalSetting(key))
                local.setValue(QString::fromUtf8(key.toRawUTF8()),
                               QString::fromUtf8(settings->getValue(key).toRawUTF8()));
        local.endGroup();
        local.sync();
    }

    if (tookOutsideChange)
        emit liveSettingsChanged();
    m_syncedSnapshot = settings->getAllProperties();
    m_syncedFileTime = file.getLastModificationTime();
    settings->setNeedsToBeSaved(false); // never let JUCE write its raw copy over the merged file
}

// Picks up other instances' changes while nothing of ours is pending.
void SettingsManager::syncSharedSettings()
{
    auto* settings = getUserSettingsOrNull();
    if (settings == nullptr)
        return;
    if (settings->getFile().getLastModificationTime() != m_syncedFileTime)
        persistSettings();
}

// ---- Settings mirrored between linked computers -------------------------

bool SettingsManager::isSyncableSetting(const QString& key)
{
    static const QStringList allowed{
        QStringLiteral("UI/autoCueEnabled"), QStringLiteral("UI/autoCueThresholdDb"),
        QStringLiteral("UI/endWarningSeconds"), QStringLiteral("UI/loadLock"),
        QStringLiteral("UI/masterMono"), QStringLiteral("UI/smartCue"), QStringLiteral("UI/splitCue"),
        QStringLiteral("Waveform/RenderStyle"), QStringLiteral("Waveform/PlayheadPosition")};
    return allowed.contains(key, Qt::CaseInsensitive);
}

void SettingsManager::noteSettingWritten(const QString& key)
{
    if (m_applyingRemote || !isSyncableSetting(key))
        return;
    auto* settings = getUserSettingsOrNull();
    if (settings == nullptr)
        return;
    const qint64 stamp = QDateTime::currentMSecsSinceEpoch();
    settings->setValue(juce::String("Sync/Stamp/") + juce::String(key.toUtf8().constData()),
                       juce::String(QString::number(stamp).toUtf8().constData()));
    persistSettings();
    emit syncableSettingChanged(key, QString::fromUtf8(settings->getValue(juce::String(key.toUtf8().constData())).toRawUTF8()),
                                stamp);
}

QVariantList SettingsManager::syncableSnapshot() const
{
    QVariantList out;
    const auto* settings = userSettings(*this);
    if (settings == nullptr)
        return out;
    const juce::StringArray keys = const_cast<juce::PropertiesFile*>(settings)->getAllProperties().getAllKeys();
    for (const auto& key : keys) {
        const QString qkey = QString::fromUtf8(key.toRawUTF8());
        if (!isSyncableSetting(qkey))
            continue;
        const qint64 stamp = QString::fromUtf8(settings->getValue(juce::String("Sync/Stamp/") + key).toRawUTF8()).toLongLong();
        if (stamp <= 0)
            continue; // never changed on any computer: nothing to share
        out.push_back(QVariantMap{{QStringLiteral("key"), qkey},
                                  {QStringLiteral("value"), QString::fromUtf8(settings->getValue(key).toRawUTF8())},
                                  {QStringLiteral("stamp"), stamp}});
    }
    return out;
}

void SettingsManager::applyRemoteSetting(const QString& key, const QString& value, qint64 stampMs)
{
    // Whatever a peer sends, only the known harmless settings may change.
    if (!isSyncableSetting(key) || value.size() > 200)
        return;
    auto* settings = getUserSettingsOrNull();
    if (settings == nullptr)
        return;
    const juce::String jkey(key.toUtf8().constData());
    const qint64 mine = QString::fromUtf8(settings->getValue("Sync/Stamp/" + jkey).toRawUTF8()).toLongLong();
    const juce::String jvalue(value.toUtf8().constData());
    if (stampMs <= mine || settings->getValue(jkey) == jvalue) {
        if (stampMs > mine) // same value, newer stamp: adopt it so we stop re-sending ours
            settings->setValue("Sync/Stamp/" + jkey, juce::String(QString::number(stampMs).toUtf8().constData()));
        if (stampMs > mine)
            persistSettings();
        return;
    }
    m_applyingRemote = true;
    settings->setValue(jkey, jvalue);
    settings->setValue("Sync/Stamp/" + jkey, juce::String(QString::number(stampMs).toUtf8().constData()));
    persistSettings();
    m_applyingRemote = false;
    emit liveSettingsChanged();
    if (key.compare(QLatin1String("Waveform/RenderStyle"), Qt::CaseInsensitive) == 0)
        emit waveformRenderStyleChanged();
    else if (key.compare(QLatin1String("Waveform/PlayheadPosition"), Qt::CaseInsensitive) == 0)
        emit waveformPlayheadPositionChanged();
}
