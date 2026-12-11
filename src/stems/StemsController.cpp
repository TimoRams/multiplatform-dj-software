#include "stems/StemsController.h"

#include "app/SettingsManager.h"
#include "library/LibraryDatabase.h"
#include "stems/StemInference.h"
#include "stems/StemSeparationService.h"
#include "stems/Utf8Path.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QStandardPaths>
#include <QDebug>
#include <QUrl>
#include <QtConcurrentRun>

#include <algorithm>
#include <array>
#include <numeric>
#include <span>
#include <thread>

namespace {
struct ModelFile {
    const char* file;
    const char* url;
    const char* sha256;
    qint64 bytes;
};
struct Model {
    const char* id;
    const char* name;
    std::span<const ModelFile> files;
};
constexpr ModelFile kStandardModel[] {
    {"htdemucs_fp16weights.onnx",
          "https://huggingface.co/StemSplitio/htdemucs-onnx/resolve/d54ed9eb60e258ea82131c6ee14578628816456a/htdemucs_fp16weights.onnx",
          "d05c269d0178d2a72ad484b10b11dd370193fc923201c3b27a99f848745db70a", 165612636},
};
constexpr ModelFile kLegacyFtModel[] {
    {"htdemucs_ft.onnx",
          "https://huggingface.co/smank/htdemucs-onnx/resolve/fb1fd25aa6260c253d86bbb4aa26b73aebc79f10/htdemucs_ft.onnx",
          "f44c3550b1c78a7fab905cad1cccedcf1f149a4cd2ce17e3eb0b7841e31ffca3", 810972210},
};
constexpr ModelFile kFtSpecialists[] {
    {"htdemucs_ft_drums_fp16weights.onnx",
     "https://huggingface.co/StemSplitio/htdemucs-ft-onnx/resolve/8616370ed541bc183dbe15fb0d54d5f49918f47e/htdemucs_ft_drums_fp16weights.onnx",
     "047764dff888cfb87da917013377d4ec7a134f7419cbe486d9c339aa17975ddd", 165612636},
    {"htdemucs_ft_bass_fp16weights.onnx",
     "https://huggingface.co/StemSplitio/htdemucs-ft-onnx/resolve/8616370ed541bc183dbe15fb0d54d5f49918f47e/htdemucs_ft_bass_fp16weights.onnx",
     "b533037176b14b2df31c92a5d5b3d5660d0811b9b360d3db761964768b079961", 165612636},
    {"htdemucs_ft_other_fp16weights.onnx",
     "https://huggingface.co/StemSplitio/htdemucs-ft-onnx/resolve/8616370ed541bc183dbe15fb0d54d5f49918f47e/htdemucs_ft_other_fp16weights.onnx",
     "b739171a7057b3107bb0711c6222d4a619b41b13a8f04026431d30f32ad2bd71", 165612636},
    {"htdemucs_ft_vocals_fp16weights.onnx",
     "https://huggingface.co/StemSplitio/htdemucs-ft-onnx/resolve/8616370ed541bc183dbe15fb0d54d5f49918f47e/htdemucs_ft_vocals_fp16weights.onnx",
     "0cbe651f535415c9d26a7bb614f7d322dd5a080fa0298f2e50f478030a994dce", 165612636},
};
static_assert(std::size(kFtSpecialists) == brockdj::stems::StemInference::kModelStems);
constexpr std::array kModels {
    Model{"htdemucs", "HTDemucs v4", kStandardModel},
    Model{"htdemucs_ft", "HTDemucs v4 FT (legacy)", kLegacyFtModel},
    Model{"htdemucs_ft_specialists", "HTDemucs v4 FT (4 specialists)", kFtSpecialists},
};

qint64 totalModelBytes(const Model& model)
{
    return std::accumulate(model.files.begin(), model.files.end(), qint64(0),
                           [](qint64 total, const ModelFile& file) { return total + file.bytes; });
}

QDir modelDirectory()
{
    const QDir data(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation));
    return QDir(data.filePath(QStringLiteral("models")));
}

bool isModelFileInstalled(const QDir& directory, const ModelFile& file)
{
    const QFileInfo info(directory, QLatin1String(file.file));
    return info.isFile() && info.size() == file.bytes;
}

int inferenceThreads()
{
    // Measured on a 14-core laptop: 4 intra-op threads is the sweet spot; more
    // threads get slower and steal cores from audio and UI.
    const auto cores = static_cast<int>(std::max(1u, std::thread::hardware_concurrency()));
    return std::clamp(cores / 2, 1, 4);
}
} // namespace

StemsController::StemsController(SettingsManager* settings, QObject* parent)
    : QObject(parent)
    , m_settings(settings)
    , m_modelOverride(qEnvironmentVariable("BROCKDJ_STEM_MODEL"))
    , m_preferGpu(std::make_shared<std::atomic<bool>>(settings && settings->stemsGpuAcceleration()))
{
    if (settings && m_modelOverride.isEmpty()) {
        const auto id = settings->getUiState(QStringLiteral("stemsModel"));
        for (int i = 0; i < static_cast<int>(kModels.size()); ++i)
            if (id == QLatin1String(kModels[i].id))
                m_modelIndex = i;
    }
    updateModelPath();
    if (!supported())
        return;

    connect(&m_cacheInventoryWatcher, &QFutureWatcher<CacheInventory>::finished, this, [this] {
        m_cacheInventoryRunning = false;
        auto result = m_cacheInventoryWatcher.result();
        if (result.generation == m_cacheInventoryGeneration) {
            m_cachedFiles = std::move(result.files);
            m_cacheSizeMb = result.sizeMb;
            ++m_cacheRevision;
            emit cacheChanged();
        }
        if (m_cacheInventoryDirty)
            refreshCacheSize();
    });
    createService();
    if (m_settings) {
        connect(m_settings, &SettingsManager::stemsGpuAccelerationChanged, this, [this] {
            m_preferGpu->store(m_settings->stemsGpuAcceleration());
            if (!m_service)
                return;
            m_service->resetInference();
            if (m_modelInstalled)
                m_service->preload();
        });
    }
    connect(&m_retiringService, &QFutureWatcher<void>::finished, this, [this] {
        if (!m_switchingModel)
            return;
        createService();
        m_switchingModel = false;
        emit modelChanged();
    });
    connect(&m_cacheWatcher, &QFileSystemWatcher::directoryChanged, this,
            [this] { m_cacheInventoryDirty = true; });
    m_monitor.setInterval(100);
    connect(&m_monitor, &QTimer::timeout, this, &StemsController::pollService);
    m_monitor.start();
}

void StemsController::createService()
{
    brockdj::stems::StemSeparationService::Config config;
    config.cacheDir = brockdj::stems::pathFromUtf8(cacheDir().toStdString());
    const auto modelPath = m_modelPath.toStdString();
    using brockdj::stems::StemInference;
    std::array<std::string, StemInference::kModelStems> specialistPaths;
    const auto& model = kModels[m_modelIndex];
    if (!modelSelectionLocked() && model.files.size() == specialistPaths.size()) {
        const auto directory = modelDirectory();
        std::transform(model.files.begin(), model.files.end(), specialistPaths.begin(),
                       [&](const ModelFile& file) { return directory.filePath(QLatin1String(file.file)).toStdString(); });
    }
    brockdj::stems::StemInferenceOptions inferenceOptions;
    auto epLibrary = qEnvironmentVariable("BROCKDJ_STEM_EP_LIBRARY");
    if (epLibrary.isEmpty()) {
#if defined(_WIN32)
        constexpr auto pluginName = "onnxruntime_providers_openvino_plugin.dll";
#else
        constexpr auto pluginName = "libonnxruntime_providers_openvino_plugin.so";
#endif
        const auto candidate = QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
            .filePath(QStringLiteral("stems-providers/openvino/%1").arg(QLatin1String(pluginName)));
        if (QFileInfo::exists(candidate))
            epLibrary = candidate;
    }
    inferenceOptions.openVinoLibraryPath = epLibrary.toStdString();
    auto gpuConfig = QJsonDocument::fromJson(brockdj::stems::kDefaultOpenVinoLoadConfig)
                         .object().value(QStringLiteral("GPU")).toObject();
    const auto compiledCache = QDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
        .filePath(QStringLiteral("stems-inference/openvino"));
    if (QDir().mkpath(compiledCache))
        gpuConfig.insert(QStringLiteral("CACHE_DIR"), compiledCache);
    inferenceOptions.openVinoLoadConfig = QJsonDocument(
        QJsonObject {{QStringLiteral("GPU"), gpuConfig}}).toJson(QJsonDocument::Compact).toStdString();
    m_service = std::make_unique<brockdj::stems::StemSeparationService>(
        config, [modelPath, specialistPaths, inferenceOptions, preferGpu = m_preferGpu](std::string& error) {
            auto options = inferenceOptions;
            options.preferGpu = preferGpu->load();
            if (!specialistPaths.front().empty())
                return brockdj::stems::createOnnxStemInference(specialistPaths, inferenceThreads(), error, options);
            return brockdj::stems::createOnnxStemInference(modelPath, inferenceThreads(), error, options);
        });
    refreshCacheSize();
    // Load the model on the first stem request on Windows ARM to avoid
    // competing with audio-device setup and the first QML frame.
#if !defined(Q_OS_WIN) || !defined(Q_PROCESSOR_ARM_64)
    if (m_modelInstalled && (!m_settings || m_settings->stemsEnabled()))
        m_service->preload();
#endif
}

QVariantList StemsController::models() const
{
    QVariantList result;
    for (const auto& model : kModels)
        result.append(QString::fromLatin1(model.name));
    return result;
}

QString StemsController::modelName() const { return QString::fromLatin1(kModels[m_modelIndex].name); }
QString StemsController::modelSizeLabel() const
{
    return tr("%1 MB").arg((totalModelBytes(kModels[m_modelIndex]) + 500000) / 1000000);
}

void StemsController::updateModelPath()
{
    const auto& model = kModels[m_modelIndex];
    if (modelSelectionLocked()) {
        m_modelPath = m_modelOverride;
        m_modelInstalled = QFileInfo(m_modelPath).isFile();
        return;
    }
    const auto directory = modelDirectory();
    m_modelPath = directory.filePath(QLatin1String(model.files.front().file));
    m_modelInstalled = std::all_of(model.files.begin(), model.files.end(), [&](const ModelFile& file) {
        return isModelFileInstalled(directory, file);
    });
}

void StemsController::selectModel(int index)
{
    if (!supported() || modelSelectionLocked() || downloading() || m_switchingModel
        || index < 0 || index >= static_cast<int>(kModels.size()) || index == m_modelIndex)
        return;

    cancelPreanalysis();
    emit modelChanging(); // Stop publishing the old model's results to the decks.
    m_switchingModel = true;
    m_modelIndex = index;
    if (m_settings)
        m_settings->setUiState(QStringLiteral("stemsModel"), QLatin1String(kModels[index].id));
    updateModelPath();
    setError({});
    m_backend.clear();
    m_acceleratorWarning.clear();
    emit backendChanged();
    const auto watched = m_cacheWatcher.directories();
    if (!watched.isEmpty())
        m_cacheWatcher.removePaths(watched);

    // Finish retiring the old session before the new one allocates its weights.
    // The controller thread and real-time audio keep running during the switch.
    auto old = std::move(m_service);
    invalidateCacheInventory();
    emit modelChanged();
    m_retiringService.setFuture(QtConcurrent::run([service = std::move(old)] {
        if (service)
            service->shutdown();
    }));
}

StemsController::~StemsController() { shutdown(); }

bool StemsController::supported() const noexcept { return brockdj::stems::onnxStemInferenceAvailable(); }

void StemsController::shutdown()
{
    m_monitor.stop();
    m_switchingModel = false;
    ++m_cacheInventoryGeneration;
    m_cacheInventoryDirty = false;
    cancelPreanalysis();
    cancelDownload();
    if (m_service)
        m_service->shutdown();
    m_retiringService.waitForFinished();
}

QString StemsController::cacheDir() const
{
    const QDir base(QStandardPaths::writableLocation(QStandardPaths::CacheLocation));
    if (m_modelIndex == 0)
        return base.filePath(QStringLiteral("stems"));
    return base.filePath(QStringLiteral("stems/%1").arg(QLatin1String(kModels[m_modelIndex].id)));
}

double StemsController::cacheSizeMb() const { return m_cacheSizeMb; }

void StemsController::invalidateCacheInventory()
{
    ++m_cacheInventoryGeneration;
    m_cachedFiles.clear();
    m_cacheSizeMb = 0;
    ++m_cacheRevision;
    emit cacheChanged();
}

void StemsController::clearCache()
{
    cancelPreanalysis();
    QDirIterator it(cacheDir(), { QStringLiteral("*.bstem") }, QDir::Files);
    while (it.hasNext()) {
        const auto path = it.next();
        if (!QFile::remove(path))
            setError(tr("Cannot remove stem cache file %1").arg(path));
    }
    invalidateCacheInventory();
    refreshCacheSize();
}

void StemsController::setLibraryDatabase(LibraryDatabase* database) { m_database = database; }

void StemsController::refreshCacheSize()
{
    m_cacheInventoryDirty = true;
    if (!m_service || m_cacheInventoryRunning)
        return;

    const auto directory = cacheDir();
    if (QDir(directory).exists() && !m_cacheWatcher.directories().contains(directory)
        && !m_cacheWatcher.addPath(directory))
        qWarning() << "[stems] Cannot monitor the stem cache directory";
    m_cacheInventoryDirty = false;
    m_cacheInventoryRunning = true;
    m_observedCacheRevision = m_service->cacheRevision();
    const auto path = brockdj::stems::pathFromUtf8(directory.toStdString());
    m_cacheInventoryWatcher.setFuture(QtConcurrent::run([path, generation = m_cacheInventoryGeneration] {
        const auto inventory = brockdj::stems::StemSeparationService::inspectCache(path);
        CacheInventory result;
        result.generation = generation;
        result.sizeMb = static_cast<double>(inventory.bytes) / (1024.0 * 1024.0);
        for (const auto& name : inventory.validFileNames)
            result.files.insert(QString::fromStdString(name));
        return result;
    }));
}

bool StemsController::hasCachedStems(const QString& filePath) const
{
    return m_service && !filePath.isEmpty()
        && m_cachedFiles.contains(QString::fromStdString(brockdj::stems::pathToUtf8(
            m_service->cacheFileFor(filePath.toStdString()).filename())));
}

double StemsController::preanalysisProgress() const noexcept
{
    return m_preanalysisTotal > 0
        ? std::clamp((m_preanalysisCompleted + m_currentPreanalysisProgress) / m_preanalysisTotal, 0.0, 1.0)
        : 0.0;
}

void StemsController::preanalyzeTrack(const QString& filePath, const QString& title)
{
    preanalyzeTracks({ QVariantMap {{ QStringLiteral("filePath"), filePath },
                                    { QStringLiteral("title"), title }} });
}

void StemsController::preanalyzeAll()
{
    if (!m_database) {
        setError(tr("The library is unavailable for stem preanalysis."));
        return;
    }
    preanalyzeTracks(m_database->getAllTrackAnalysisItems(true));
}

void StemsController::preanalyzePlaylist(const QString& playlistId)
{
    if (!m_database || playlistId.isEmpty()) {
        setError(tr("Select a playlist before starting stem preanalysis."));
        return;
    }
    preanalyzeTracks(m_database->getPlaylistAnalysisItems(playlistId, true));
}

void StemsController::preanalyzeTracks(const QVariantList& tracks)
{
    if (!available() || !m_service) {
        setError(supported()
            ? tr("Install the stem model in Settings > Stems before starting stem preanalysis.")
            : tr("Stem separation is unavailable in this build."));
        return;
    }
    if (!m_preanalysisRunning) {
        refreshCacheSize();
        m_batchPaths.clear();
        m_preanalysisTotal = m_preanalysisCompleted = m_preanalysisFailed = 0;
        m_currentPreanalysisProgress = 0.0;
    }
    setError({});
    for (const auto& entry : tracks) {
        auto item = entry.toMap();
        QString path = item.value(QStringLiteral("filePath")).toString();
        if (QUrl(path).isLocalFile())
            path = QUrl(path).toLocalFile();
        if (path.isEmpty()) {
            setError(tr("A selected track has no local audio file."));
            continue;
        }
        const QFileInfo info(path);
        const auto canonical = info.canonicalFilePath();
        path = canonical.isEmpty() ? info.absoluteFilePath() : canonical;
        if (m_batchPaths.contains(path))
            continue;
        if (m_preanalysisTotal >= 4096) {
            setError(tr("The stem preanalysis queue is full (4096 tracks)."));
            break;
        }
        m_batchPaths.insert(path);
        ++m_preanalysisTotal;
        item.insert(QStringLiteral("filePath"), path);
        m_preanalysisQueue.append(item);
    }
    if (m_preanalysisTotal == 0 && m_error.isEmpty())
        setError(tr("No tracks were selected for stem preanalysis."));
    if (!m_preanalysisJob)
        startNextPreanalysis();
    emit preanalysisChanged();
}

void StemsController::startNextPreanalysis()
{
    m_currentPreanalysisProgress = 0.0;
    if (m_preanalysisQueue.isEmpty()) {
        m_preanalysisRunning = false;
        m_preanalysisTitle.clear();
        m_preanalysisJob.reset();
        return;
    }
    const auto item = m_preanalysisQueue.takeFirst().toMap();
    const auto path = item.value(QStringLiteral("filePath")).toString();
    m_preanalysisTitle = item.value(QStringLiteral("title")).toString();
    if (m_preanalysisTitle.isEmpty())
        m_preanalysisTitle = QFileInfo(path).completeBaseName();
    m_preanalysisRunning = true;
    m_preanalysisJob = std::make_shared<brockdj::stems::StemJobStatus>();
    m_service->submitPreanalysis(path.toStdString(), m_preanalysisJob);
}

void StemsController::cancelPreanalysis()
{
    if (m_service)
        m_service->cancelPreanalysis();
    m_preanalysisJob.reset();
    m_preanalysisQueue.clear();
    m_batchPaths.clear();
    m_preanalysisRunning = false;
    m_preanalysisTitle.clear();
    m_preanalysisTotal = m_preanalysisCompleted = m_preanalysisFailed = 0;
    m_currentPreanalysisProgress = 0.0;
    emit preanalysisChanged();
}

void StemsController::pollService()
{
    if (!m_service)
        return;
    if (m_cacheInventoryDirty || m_service->cacheRevision() != m_observedCacheRevision)
        refreshCacheSize();
    const auto backend = QString::fromStdString(m_service->inferenceBackend());
    const auto warning = QString::fromStdString(m_service->acceleratorWarning());
    if (m_backend != backend || m_acceleratorWarning != warning) {
        m_backend = backend;
        m_acceleratorWarning = warning;
        emit backendChanged();
    }
    if (!m_preanalysisJob)
        return;
    using brockdj::stems::StemJobState;
    const auto state = m_preanalysisJob->state.load();
    if (state == StemJobState::Ready || state == StemJobState::Failed) {
        ++m_preanalysisCompleted;
        if (state == StemJobState::Failed) {
            ++m_preanalysisFailed;
            const auto message = tr("Stem preanalysis failed for %1: %2")
                .arg(m_preanalysisTitle, QString::fromStdString(m_preanalysisJob->error()));
            qWarning().noquote() << message;
            setError(message);
        }
        m_preanalysisJob.reset();
        startNextPreanalysis();
        emit preanalysisChanged();
    } else {
        const double progress = m_preanalysisJob->progress.load();
        if (progress != m_currentPreanalysisProgress) {
            m_currentPreanalysisProgress = progress;
            emit preanalysisChanged();
        }
    }
}

void StemsController::setError(const QString& error)
{
    if (m_error == error)
        return;
    m_error = error;
    emit errorChanged();
}

void StemsController::refreshModelState()
{
    const bool installed = m_modelInstalled;
    updateModelPath();
    if (!installed && m_modelInstalled && m_service) {
        m_service->resetInference();
        if (!m_settings || m_settings->stemsEnabled())
            m_service->preload();
    }
    if (installed != m_modelInstalled)
        emit modelChanged();
}

void StemsController::downloadModel()
{
    if (m_reply || !supported() || m_modelInstalled || m_switchingModel || modelSelectionLocked())
        return;
    setError({});
    if (!QDir().mkpath(QFileInfo(m_modelPath).absolutePath())) {
        setError(tr("Cannot create the stem model directory."));
        return;
    }
    if (!startModelFileDownload())
        refreshModelState();
}

bool StemsController::startModelFileDownload()
{
    const auto& model = kModels[m_modelIndex];
    const auto directory = modelDirectory();
    qint64 installedBytes = 0;
    std::size_t index = model.files.size();
    for (std::size_t i = 0; i < model.files.size(); ++i) {
        if (isModelFileInstalled(directory, model.files[i]))
            installedBytes += model.files[i].bytes;
        else if (index == model.files.size())
            index = i;
    }
    if (index == model.files.size())
        return false;

    const auto& file = model.files[index];
    m_downloadFileIndex = index;
    m_partFile = std::make_unique<QSaveFile>(directory.filePath(QLatin1String(file.file)));
    if (!m_partFile->open(QIODevice::WriteOnly)) {
        setError(tr("Cannot write the stem model: %1").arg(m_partFile->errorString()));
        m_partFile.reset();
        return false;
    }
    m_hash = std::make_unique<QCryptographicHash>(QCryptographicHash::Sha256);
    if (!m_network)
        m_network = new QNetworkAccessManager(this);
    QNetworkRequest request { QUrl(QString::fromLatin1(file.url)) };
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(60000);
    m_reply = m_network->get(request);
    const auto total = static_cast<double>(totalModelBytes(model));
    m_downloadProgress = static_cast<double>(installedBytes) / total;
    connect(m_reply, &QNetworkReply::readyRead, this, [this] {
        const auto chunk = m_reply->readAll();
        if (m_partFile->write(chunk) != chunk.size()) {
            setError(tr("Cannot write the stem model: %1").arg(m_partFile->errorString()));
            cancelDownload();
            return;
        }
        m_hash->addData(chunk);
    });
    connect(m_reply, &QNetworkReply::downloadProgress, this,
            [this, installedBytes, bytes = file.bytes, total](qint64 received, qint64) {
        m_downloadProgress = static_cast<double>(installedBytes + std::clamp(received, qint64(0), bytes)) / total;
        emit downloadChanged();
    });
    connect(m_reply, &QNetworkReply::finished, this, [this] { finishDownload(); });
    emit downloadChanged();
    return true;
}

void StemsController::finishDownload()
{
    if (!m_reply)
        return;
    auto* reply = m_reply;
    m_reply = nullptr;
    reply->deleteLater();
    const auto rest = reply->readAll();
    bool installed = false;
    if (reply->error() != QNetworkReply::NoError) {
        setError(tr("Download failed: %1").arg(reply->errorString()));
        m_partFile->cancelWriting();
    } else if (m_partFile->write(rest) != rest.size()) {
        setError(tr("Cannot write the stem model: %1").arg(m_partFile->errorString()));
        m_partFile->cancelWriting();
    } else {
        m_hash->addData(rest);
        const auto& file = kModels[m_modelIndex].files[m_downloadFileIndex];
        if (m_partFile->size() != file.bytes || m_hash->result().toHex() != QByteArray(file.sha256)) {
            setError(tr("Downloaded model is corrupt (checksum mismatch)"));
            m_partFile->cancelWriting();
        } else if (!m_partFile->commit()) {
            setError(tr("Cannot install the stem model: %1").arg(m_partFile->errorString()));
        } else
            installed = true;
    }
    m_partFile.reset();
    m_hash.reset();
    if (installed && startModelFileDownload())
        return;
    m_downloadProgress = 0.0;
    refreshModelState();
    emit downloadChanged();
}

void StemsController::cancelDownload()
{
    if (!m_reply)
        return;
    auto* reply = m_reply;
    m_reply = nullptr;
    reply->disconnect(this);
    reply->abort();
    reply->deleteLater();
    if (m_partFile) {
        m_partFile->cancelWriting();
        m_partFile.reset();
    }
    m_hash.reset();
    m_downloadProgress = 0.0;
    emit downloadChanged();
}
