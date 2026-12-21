#include "library/devices/DeviceLibraryManager.h"
#include <QAbstractListModel>
#include "EngineLibrary.h"
#include "ContainedMediaPath.h"
#include "library/devices/rekordbox/LocalRbDatabase.h"
#include "library/PlainTrackSearch.h"
#include "library/devices/rekordbox/RekordboxAnalysisWriter.h"
#include <QUuid>

#include "library/devices/rekordbox/RekordboxDeviceSource.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QSaveFile>
#include <QStorageInfo>
#include <QUrl>
#include <QDeadlineTimer>
#include <QProcess>
#ifdef Q_OS_UNIX
#include <unistd.h>
#endif
#if defined(Q_OS_WIN)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#elif defined(Q_OS_MACOS)
#include <DiskArbitration/DiskArbitration.h>
#endif

#if defined(BROCKDJ_HAS_QT_DBUS)
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusError>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QtDBus/qdbusmetatype.h>
#endif

#include <algorithm>
#include <cmath>
#include <functional>
#include <QSet>
#include <utility>

#ifdef __linux__
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#if defined(BROCKDJ_HAS_QT_DBUS)
using UDisksInterfaceMap = QMap<QString, QVariantMap>;
using UDisksManagedObjects = QMap<QDBusObjectPath, UDisksInterfaceMap>;
Q_DECLARE_METATYPE(UDisksInterfaceMap)
Q_DECLARE_METATYPE(UDisksManagedObjects)
#endif

namespace {

#if defined(Q_OS_WIN)
std::optional<DWORD> diskNumber(const wchar_t* path, bool requireHotplug = false)
{
    const HANDLE handle = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                      nullptr, OPEN_EXISTING, 0, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    STORAGE_DEVICE_NUMBER number{};
    STORAGE_HOTPLUG_INFO hotplug{};
    DWORD size = 0;
    const bool valid = DeviceIoControl(handle, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0,
                                        &number, sizeof(number), &size, nullptr)
        && number.DeviceType == FILE_DEVICE_DISK
        && (!requireHotplug || (DeviceIoControl(handle, IOCTL_STORAGE_GET_HOTPLUG_INFO,
                   nullptr, 0, &hotplug, sizeof(hotplug), &size, nullptr) && hotplug.DeviceHotplug));
    CloseHandle(handle);
    return valid ? std::optional<DWORD>(number.DeviceNumber) : std::nullopt;
}

QString ejectWindowsDisk(DWORD disk)
{
    // GUID_DEVINTERFACE_DISK.
    constexpr GUID diskClass{0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}};
    const auto devices = SetupDiGetClassDevsW(&diskClass, nullptr, nullptr,
                                               DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (devices == INVALID_HANDLE_VALUE)
        return QStringLiteral("Windows could not enumerate storage devices.");
    QString error = QStringLiteral("The removable disk is no longer available.");
    for (DWORD i = 0; ; ++i) {
        SP_DEVICE_INTERFACE_DATA interfaceData{sizeof(SP_DEVICE_INTERFACE_DATA)};
        if (!SetupDiEnumDeviceInterfaces(devices, nullptr, &diskClass, i, &interfaceData))
            break;
        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || size > 65536)
            continue;
        std::vector<DWORD> storage((size + sizeof(DWORD) - 1) / sizeof(DWORD));
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(storage.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        SP_DEVINFO_DATA info{sizeof(SP_DEVINFO_DATA)};
        if (!SetupDiGetDeviceInterfaceDetailW(devices, &interfaceData, detail, size, nullptr, &info)
            || diskNumber(detail->DevicePath, true) != std::optional<DWORD>(disk))
            continue;
        PNP_VETO_TYPE veto{};
        WCHAR name[MAX_PATH]{};
        const auto result = CM_Request_Device_EjectW(info.DevInst, &veto, name, MAX_PATH, 0);
        error = result == CR_SUCCESS ? QString{}
            : QStringLiteral("Windows refused safe removal (code %1, veto %2).").arg(result).arg(int(veto));
        break;
    }
    SetupDiDestroyDeviceInfoList(devices);
    return error;
}
#endif

QString nativeRemovableDisk(const QStorageInfo& storage)
{
#if defined(Q_OS_WIN)
    const auto root = storage.rootPath();
    if (root.size() != 3 || root.at(1) != QLatin1Char(':'))
        return {};
    const auto volume = QStringLiteral("\\\\.\\") + root.left(2);
    const auto number = diskNumber(reinterpret_cast<const wchar_t*>(volume.utf16()), true);
    return number ? QString::number(*number) : QString{};
#elif defined(Q_OS_MACOS)
    const auto session = DASessionCreate(kCFAllocatorDefault);
    if (!session)
        return {};
    const auto volume = DADiskCreateFromBSDName(kCFAllocatorDefault, session, storage.device().constData());
    const auto disk = volume ? DADiskCopyWholeDisk(volume) : nullptr;
    const auto description = disk ? DADiskCopyDescription(disk) : nullptr;
    const auto internal = description ? CFDictionaryGetValue(description, kDADiskDescriptionDeviceInternalKey) : nullptr;
    const auto name = disk ? DADiskGetBSDName(disk) : nullptr;
    const auto result = internal == kCFBooleanFalse && name ? QString::fromLatin1(name) : QString{};
    if (description) CFRelease(description);
    if (disk) CFRelease(disk);
    if (volume) CFRelease(volume);
    CFRelease(session);
    return result;
#else
    Q_UNUSED(storage)
    return {};
#endif
}

#if defined(BROCKDJ_HAS_QT_DBUS)
constexpr auto kUDisksService = "org.freedesktop.UDisks2";
constexpr auto kUDisksRoot = "/org/freedesktop/UDisks2";
constexpr auto kObjectManagerInterface = "org.freedesktop.DBus.ObjectManager";
constexpr auto kBlockInterface = "org.freedesktop.UDisks2.Block";
constexpr auto kFilesystemInterface = "org.freedesktop.UDisks2.Filesystem";
constexpr auto kDriveInterface = "org.freedesktop.UDisks2.Drive";

QDBusPendingCall deviceOperationCall(const QString& path, const char* interface,
                                    const QString& method)
{
    auto message = QDBusMessage::createMethodCall(
        QString::fromLatin1(kUDisksService), path,
        QString::fromLatin1(interface), method);
    message.setArguments({QVariantMap {}});
    message.setInteractiveAuthorizationAllowed(true);
    return QDBusConnection::systemBus().asyncCall(message);
}

QString firstMountPoint(const QVariant& value)
{
    const QList<QByteArray> mountPoints = value.value<QList<QByteArray>>();
    if (!mountPoints.isEmpty()) {
        QByteArray bytes = mountPoints.front();
        while (!bytes.isEmpty() && bytes.back() == '\0')
            bytes.chop(1);
        return QDir::cleanPath(QString::fromUtf8(bytes));
    }

    if (!value.canConvert<QDBusArgument>())
        return {};
    const QDBusArgument argument = value.value<QDBusArgument>();
    argument.beginArray();
    if (argument.atEnd()) {
        argument.endArray();
        return {};
    }
    QByteArray bytes;
    argument >> bytes;
    argument.endArray();
    while (!bytes.isEmpty() && bytes.back() == '\0')
        bytes.chop(1);
    return QDir::cleanPath(QString::fromUtf8(bytes));
}

QString objectPath(const QVariant& value)
{
    return value.value<QDBusObjectPath>().path();
}

QString operationError(const QString& action, const QDBusError& error)
{
    const QString detail = error.message().trimmed();
    return detail.isEmpty() ? QStringLiteral("%1 failed").arg(action)
                            : QStringLiteral("%1 failed: %2").arg(action, detail);
}
#endif

QString stableDeviceId(const QByteArray& device, const QString& name,
                       const QByteArray& fileSystemType, const QString& fallbackRoot)
{
    QByteArray identity = device;
    if (!device.startsWith("uuid:")) {
        identity += '\0';
        identity += name.toUtf8();
        identity += '\0';
        identity += fileSystemType;
    }
    if (device.isEmpty()) {
        identity += '\0';
        identity += QDir::cleanPath(fallbackRoot).toUtf8();
    }
    return QString::fromLatin1(
        QCryptographicHash::hash(identity, QCryptographicHash::Sha256).toHex().left(20));
}

QString displayDeviceName(const QString& volumeLabel, const QString& libraryName)
{
    if (libraryName.isEmpty() || libraryName.compare(volumeLabel, Qt::CaseInsensitive) == 0)
        return volumeLabel;
    return volumeLabel + QStringLiteral(" / ") + libraryName;
}

bool hasFile(const QString& root, const QString& relative)
{
    const QFileInfo info(QDir(root).filePath(relative));
    return info.exists() && info.isFile() && info.isReadable();
}

rekordbox::DeviceLibraryKind detectLibrary(const QString& root, bool& hasEngine)
{
    using Kind = rekordbox::DeviceLibraryKind;
    hasEngine = hasFile(root, brockdj::engineusb::databasePath);
    if (hasFile(root, QStringLiteral("PIONEER/rekordbox/exportLibrary.db")))
        return Kind::DeviceLibraryPlus;
    if (hasFile(root, QStringLiteral("PIONEER/rekordbox/export.pdb")))
        return Kind::LegacyPdb;
    return hasEngine ? Kind::EngineDj : Kind::GenericUsb;
}

bool likelyRemovableMount(const QString& root)
{
#ifdef Q_OS_LINUX
    return root.startsWith(QStringLiteral("/run/media/"))
        || root.startsWith(QStringLiteral("/media/"))
        || root.startsWith(QStringLiteral("/mnt/"));
#elif defined(Q_OS_MACOS)
    return root.startsWith(QStringLiteral("/Volumes/"));
#elif defined(Q_OS_WIN)
    return root.size() >= 3 && root.at(1) == QLatin1Char(':');
#else
    return root != QDir::rootPath();
#endif
}

void lowerDeviceWorkerPriority()
{
#ifdef __linux__
    const pid_t tid = static_cast<pid_t>(syscall(SYS_gettid));
    setpriority(PRIO_PROCESS, static_cast<id_t>(tid), 15);
#ifdef SYS_ioprio_set
    constexpr int kWhoProcess = 1;
    constexpr int kIdleClass = 3;
    syscall(SYS_ioprio_set, kWhoProcess, 0, kIdleClass << 13);
#endif
#endif
}

QString normalized(const QString& value)
{
    return value.trimmed().toCaseFolded();
}

QVariantList aggregateValues(const rekordbox::DeviceIndex& index,
                             const std::function<QString(const rekordbox::Track&)>& getter)
{
    QHash<QString, QPair<QString, int>> counts;
    for (const auto& track : index.tracks) {
        const QString display = getter(track).trimmed();
        const QString key = display.toCaseFolded();
        auto& entry = counts[key];
        if (entry.first.isEmpty())
            entry.first = display.isEmpty() ? QStringLiteral("(Unknown)") : display;
        ++entry.second;
    }
    QVariantList result;
    result.reserve(counts.size());
    for (const auto& entry : counts.asKeyValueRange()) {
        QVariantMap item;
        item.insert(QStringLiteral("name"), entry.second.first);
        item.insert(QStringLiteral("trackCount"), entry.second.second);
        result.append(item);
    }
    std::sort(result.begin(), result.end(), [](const QVariant& a, const QVariant& b) {
        return a.toMap().value(QStringLiteral("name")).toString().localeAwareCompare(
                   b.toMap().value(QStringLiteral("name")).toString()) < 0;
    });
    return result;
}

} // namespace

struct DeviceLibraryManager::UsbEditSession {
    QString token;
    QString deck;
    std::shared_ptr<const rekordbox::DeviceIndex> index;
    rekordbox::Track track;
    std::atomic<bool> attached {true};
    // Used only by the device worker after the session is published.
    QByteArray revision;
    rekordbox::Analysis currentAnalysis;
    qint64 gridOffsetMs = 0;
    int bpm100 = 0;
};

struct DeviceLibraryManager::DeviceState {
    QString id;
    // Display name: the name the device was given in the exporting library
    // software when it carries one, otherwise the filesystem volume label.
    QString name;
    // The volume label as the operating system reports it. Kept separately so
    // the UI can show both — they are frequently different.
    QString volumeLabel;
    // Name and accent colour the device was assigned in the exporting library
    // software. Empty when the device was never given an identity.
    QString libraryName;
    QString colorHex;
    // Mount path the identity above was read for. Reading it means decrypting a
    // database on the connected medium, which is far too expensive to repeat on
    // every discovery pass — and pointless, because the identity cannot change
    // while the device stays mounted.
    QString identityMountPath;
    QString mountPath;
    QString fileSystemType;
    QString systemObjectPath;
    QString driveObjectPath;
    bool link = false;            // library of another BROCKDJ instance (BROCKDJ Link)
    QString linkInstance;
    bool ready = false;
    bool localRbLocked = false;
    bool volumeReadOnly = false;
    bool scanning = false;
    bool systemManaged = false;
    bool operationPending = false;
    bool canPowerOff = false;
    bool ejectable = false;
    int pendingAnalysisReads = 0;
    quint64 scanGeneration = 0;
    bool hasEngine = false;
    rekordbox::DeviceLibraryKind kind = rekordbox::DeviceLibraryKind::GenericUsb;
    std::shared_ptr<const rekordbox::DeviceIndex> index;
    QString status;
};

struct DeviceLibraryManager::SystemVolume {
    QByteArray device;
    QByteArray stableIdentity;
    QString name;
    QString mountPath;
    QByteArray fileSystemType;
    QString objectPath;
    QString driveObjectPath;
    bool volumeReadOnly = false;
    bool canPowerOff = false;
    bool ejectable = false;
};

struct DeviceLibraryManager::EjectOperation {
    QStringList deviceIds;
    QStringList fileSystemObjects;
    QString driveObjectPath;
    bool canPowerOff = false;
    bool ejectable = false;
    QHash<QString, QString> mountPaths;
    QDeadlineTimer deadline{60'000};
};

class DeviceLibraryManager::TrackModel final : public QAbstractListModel
{
public:
    int rowCount(const QModelIndex& parent = {}) const override
    {
        return parent.isValid() ? 0 : (m_index ? m_rows.size() : m_usbRows.size());
    }

    QHash<int, QByteArray> roleNames() const override
    {
        return {{Qt::UserRole, "trackRow"}};
    }

    QVariant data(const QModelIndex& index, int role) const override
    {
        return index.isValid() && role == Qt::UserRole ? row(index.row()) : QVariant{};
    }

    QVariantMap row(int i) const
    {
        if (i < 0 || i >= rowCount())
            return {};
        return m_index ? trackMap(*m_rows.at(i), QStringLiteral("local-rb"), m_index->mountPath)
                       : m_usbRows.at(i).toMap();
    }

    int indexOf(const QString& id) const
    {
        for (int i = 0; i < rowCount(); ++i) {
            const auto candidate = m_index ? m_rows.at(i)->sourceAwareId
                                           : m_usbRows.at(i).toMap().value(QStringLiteral("trackId")).toString();
            if (candidate == id)
                return i;
        }
        return -1;
    }

    QVariantList rows() const
    {
        if (!m_index)
            return m_usbRows;
        QVariantList result;
        result.reserve(m_rows.size());
        for (int i = 0; i < rowCount(); ++i)
            result.append(row(i));
        return result;
    }

    void captureLocalRows(WorkerTask& task) const
    {
        task.previousRowIndex = m_index;
        task.previousRows = m_rows;
    }

    void updateLocalRows(std::shared_ptr<const rekordbox::DeviceIndex> index,
                         QVector<const rekordbox::Track*> rows, int firstChanged, int lastChanged)
    {
        m_rows = std::move(rows);
        m_index = std::move(index);
        if (firstChanged <= lastChanged)
            emit dataChanged(this->index(firstChanged), this->index(lastChanged), {Qt::UserRole});
    }

    void replace(QVariantList usbRows, std::shared_ptr<const rekordbox::DeviceIndex> index = {},
                 QVector<const rekordbox::Track*> rows = {})
    {
        if (m_index == index && m_rows == rows && m_usbRows == usbRows)
            return;
        beginResetModel();
        m_usbRows = std::move(usbRows);
        m_rows = std::move(rows);
        m_index = std::move(index);
        endResetModel();
    }

private:
    QVariantList m_usbRows;
    std::shared_ptr<const rekordbox::DeviceIndex> m_index;
    QVector<const rekordbox::Track*> m_rows;
};

DeviceLibraryManager::DeviceLibraryManager(QObject* parent)
    : DeviceLibraryManager(true, parent)
{
}

DeviceLibraryManager::DeviceLibraryManager(bool automaticDiscovery, QObject* parent)
    : QObject(parent)
    , m_trackModel(std::make_unique<TrackModel>())
{
#if defined(BROCKDJ_HAS_QT_DBUS)
    qDBusRegisterMetaType<UDisksInterfaceMap>();
    qDBusRegisterMetaType<UDisksManagedObjects>();
#endif
    m_worker = std::thread([this] { workerLoop(false); });
    m_pollTimer.setInterval(2000);
    m_pollTimer.setTimerType(Qt::VeryCoarseTimer);
    connect(&m_pollTimer, &QTimer::timeout, this, &DeviceLibraryManager::rescanNow);
    if (automaticDiscovery) {
#if defined(BROCKDJ_HAS_QT_DBUS)
        auto bus = QDBusConnection::systemBus();
        const auto service = QString::fromLatin1(kUDisksService);
        const auto root = QString::fromLatin1(kUDisksRoot);
        const auto objectManager = QString::fromLatin1(kObjectManagerInterface);
        bus.connect(service, root, objectManager, QStringLiteral("InterfacesRemoved"),
                    this, SLOT(rescanNow()));
        bus.connect(service, root, objectManager, QStringLiteral("InterfacesAdded"),
                    this, SLOT(rescanNow()));
        bus.connect(service, {}, QStringLiteral("org.freedesktop.DBus.Properties"),
                    QStringLiteral("PropertiesChanged"), {QString::fromLatin1(kFilesystemInterface)},
                    {}, this, SLOT(rescanNow()));
#endif
        m_pollTimer.start();
        QTimer::singleShot(0, this, &DeviceLibraryManager::rescanNow);
    }
}

QAbstractItemModel* DeviceLibraryManager::trackModel() const { return m_trackModel.get(); }
int DeviceLibraryManager::trackCount() const { return m_trackModel->rowCount(); }
QVariantMap DeviceLibraryManager::trackAt(int row) const { return m_trackModel->row(row); }
int DeviceLibraryManager::indexOfTrack(const QString& id) const { return m_trackModel->indexOf(id); }
QVariantList DeviceLibraryManager::currentTracks() const { return m_trackModel->rows(); }

void DeviceLibraryManager::clearTrackRows()
{
    m_trackModel->replace({});
    setTrackRowsLoading(false);
}

void DeviceLibraryManager::setTrackRowsLoading(bool loading)
{
    if (m_trackRowsLoading == loading)
        return;
    m_trackRowsLoading = loading;
    emit trackRowsLoadingChanged();
}

DeviceLibraryManager::~DeviceLibraryManager()
{
    m_pollTimer.stop();
    {
        std::lock_guard lock(m_workerMutex);
        m_workerStopping = true;
        std::erase_if(m_tasks, [](const WorkerTask& task) {
            return task.kind != WorkerTask::Kind::Edit && task.kind != WorkerTask::Kind::Recover;
        });
        m_localBrowserTasks.clear();
    }
    m_workerCondition.notify_all();
    m_localBrowserCondition.notify_all();
    if (m_localBrowserWorker.joinable())
        m_localBrowserWorker.join();
    if (m_worker.joinable())
        m_worker.join();
    m_usbWriteAllowed->store(false);
}

void DeviceLibraryManager::refreshExport(const QString& mountPath)
{
    for (auto& device : m_devices) {
        if (device.mountPath != mountPath || !device.ready || device.kind == rekordbox::DeviceLibraryKind::LocalRb)
            continue;
        device.kind = detectLibrary(mountPath, device.hasEngine);
        device.identityMountPath.clear();
        queueIndex(device.id);
        publishDevices();
        return;
    }
    rescanNow();
}

void DeviceLibraryManager::rescanNow()
{
#if defined(BROCKDJ_HAS_QT_DBUS)
    refreshSystemVolumes();
#else
    inspectStorageVolumes(QStorageInfo::mountedVolumes());
#endif
}

void DeviceLibraryManager::refreshSystemVolumes()
{
#if defined(BROCKDJ_HAS_QT_DBUS)
    if (m_systemRefreshPending) {
        m_systemRefreshAgain = true;
        return;
    }

    const QDBusConnection bus = QDBusConnection::systemBus();
    if (!bus.isConnected()) {
        inspectStorageVolumes(QStorageInfo::mountedVolumes());
        return;
    }

    QDBusInterface objectManager(QString::fromLatin1(kUDisksService),
                                 QString::fromLatin1(kUDisksRoot),
                                 QString::fromLatin1(kObjectManagerInterface), bus);
    if (!objectManager.isValid()) {
        inspectStorageVolumes(QStorageInfo::mountedVolumes());
        return;
    }

    m_systemRefreshPending = true;
    auto* watcher = new QDBusPendingCallWatcher(
        objectManager.asyncCall(QStringLiteral("GetManagedObjects")), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher](QDBusPendingCallWatcher*) {
        m_systemRefreshPending = false;
        const bool refreshAgain = std::exchange(m_systemRefreshAgain, false);
        const QDBusPendingReply<UDisksManagedObjects> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            inspectStorageVolumes(QStorageInfo::mountedVolumes());
            if (refreshAgain)
                QTimer::singleShot(0, this, &DeviceLibraryManager::refreshSystemVolumes);
            return;
        }

        const UDisksManagedObjects objects = reply.value();
        QVector<SystemVolume> volumes;
        volumes.reserve(objects.size());
        for (auto objectIt = objects.cbegin(); objectIt != objects.cend(); ++objectIt) {
            const UDisksInterfaceMap& interfaces = objectIt.value();
            const auto blockIt = interfaces.constFind(QString::fromLatin1(kBlockInterface));
            const auto fileSystemIt = interfaces.constFind(
                QString::fromLatin1(kFilesystemInterface));
            if (blockIt == interfaces.cend() || fileSystemIt == interfaces.cend())
                continue;

            const QVariantMap& block = blockIt.value();
            if (block.value(QStringLiteral("HintIgnore")).toBool()
                || block.value(QStringLiteral("HintSystem")).toBool()) {
                continue;
            }
            const QString usage = block.value(QStringLiteral("IdUsage")).toString();
            if (!usage.isEmpty() && usage != QStringLiteral("filesystem"))
                continue;

            const QString drivePath = objectPath(block.value(QStringLiteral("Drive")));
            const auto driveObject = objects.constFind(QDBusObjectPath(drivePath));
            if (drivePath.isEmpty() || drivePath == QStringLiteral("/")
                || driveObject == objects.cend()) {
                continue;
            }
            const auto driveIt = driveObject->constFind(QString::fromLatin1(kDriveInterface));
            if (driveIt == driveObject->cend())
                continue;
            const QVariantMap& drive = driveIt.value();
            const bool usb = drive.value(QStringLiteral("ConnectionBus")).toString()
                                 .compare(QStringLiteral("usb"), Qt::CaseInsensitive) == 0;
            const bool removable = drive.value(QStringLiteral("Removable")).toBool()
                || drive.value(QStringLiteral("MediaRemovable")).toBool()
                || drive.value(QStringLiteral("Ejectable")).toBool()
                || drive.value(QStringLiteral("CanPowerOff")).toBool();
            if (!usb && !removable)
                continue;

            SystemVolume volume;
            volume.device = block.value(QStringLiteral("PreferredDevice")).toByteArray();
            if (volume.device.isEmpty())
                volume.device = block.value(QStringLiteral("Device")).toByteArray();
            while (!volume.device.isEmpty() && volume.device.back() == '\0')
                volume.device.chop(1);
            const QByteArray uuid = block.value(QStringLiteral("IdUUID"))
                                        .toString().trimmed().toUtf8();
            volume.stableIdentity = uuid.isEmpty() ? volume.device
                                                   : QByteArrayLiteral("uuid:") + uuid;
            volume.fileSystemType = block.value(QStringLiteral("IdType")).toString().toLatin1();
            volume.mountPath = firstMountPoint(
                fileSystemIt->value(QStringLiteral("MountPoints")));
            volume.objectPath = objectIt.key().path();
            volume.driveObjectPath = drivePath;
            volume.volumeReadOnly = block.value(QStringLiteral("ReadOnly")).toBool();
            volume.canPowerOff = drive.value(QStringLiteral("CanPowerOff")).toBool();
            volume.ejectable = drive.value(QStringLiteral("Ejectable")).toBool();

            volume.name = block.value(QStringLiteral("IdLabel")).toString().trimmed();
            if (volume.name.isEmpty())
                volume.name = block.value(QStringLiteral("HintName")).toString().trimmed();
            if (volume.name.isEmpty()) {
                volume.name = (drive.value(QStringLiteral("Vendor")).toString().trimmed()
                               + QLatin1Char(' ')
                               + drive.value(QStringLiteral("Model")).toString().trimmed())
                                  .trimmed();
            }
            if (volume.name.isEmpty())
                volume.name = QFileInfo(QString::fromUtf8(volume.device)).fileName();
            if (volume.name.isEmpty())
                volume.name = QStringLiteral("USB device");
            volumes.append(std::move(volume));
        }
        applySystemVolumes(std::move(volumes));
        if (refreshAgain)
            QTimer::singleShot(0, this, &DeviceLibraryManager::refreshSystemVolumes);
    });
#else
    inspectStorageVolumes(QStorageInfo::mountedVolumes());
#endif
}

void DeviceLibraryManager::applySystemVolumes(QVector<SystemVolume> volumes)
{
    QSet<QString> present;
    for (const SystemVolume& volume : std::as_const(volumes)) {
        const QString id = stableDeviceId(volume.stableIdentity.isEmpty()
                                              ? volume.device : volume.stableIdentity,
                                          volume.name,
                                          volume.fileSystemType, volume.objectPath);
        present.insert(id);
        const bool existed = m_devices.contains(id);
        DeviceState state = existed ? m_devices.value(id) : DeviceState {};
        const bool wasMounted = state.ready;
        const QString previousMountPath = state.mountPath;
        const bool mounted = !volume.mountPath.isEmpty();

        state.id = id;
        state.volumeLabel = volume.name;
        state.mountPath = volume.mountPath;
        state.fileSystemType = QString::fromLatin1(volume.fileSystemType);
        state.systemObjectPath = volume.objectPath;
        state.driveObjectPath = volume.driveObjectPath;
        state.systemManaged = true;
        state.ready = mounted;
        state.volumeReadOnly = volume.volumeReadOnly;
        state.canPowerOff = volume.canPowerOff;
        state.ejectable = volume.ejectable;

        if (wasMounted && (!mounted || previousMountPath != volume.mountPath)) {
            state.index.reset();
            state.scanning = false;
            ++state.scanGeneration;
            for (const auto& session : std::as_const(m_usbEditSessions))
            if (session->index->deviceId == id) session->attached.store(false);
        emit deviceRemoved(id);
        }

        if (mounted) {
            // Read once per mount, not once per poll: opening the identity
            // database derives a key, which costs far more than the two-second
            // discovery interval can afford on the GUI thread. It is read
            // independently of which library format is used for tracks below: a
            // device can carry both, and only the newer one holds the name.
            if (m_usbReadEnabled && state.identityMountPath != volume.mountPath) {
                const rekordbox::DeviceIdentity identity =
                    rekordbox::DeviceIdentityReader{}.readReadOnly(volume.mountPath);
                state.libraryName = identity.name;
                state.colorHex = rekordbox::DeviceIdentityReader::colorHex(identity.color);
                state.identityMountPath = volume.mountPath;
            }
            state.kind = detectLibrary(volume.mountPath, state.hasEngine);
            if (!state.operationPending) {
                if (state.kind == rekordbox::DeviceLibraryKind::GenericUsb)
                    state.status = QStringLiteral("Mounted");
                else if (state.index)
                    state.status = QStringLiteral("%1 tracks · %2 playlists")
                                       .arg(state.index->tracks.size())
                                       .arg(state.index->playlists.size());
                if (state.index && !state.index->warning.isEmpty())
                    state.status += QStringLiteral(" · ") + state.index->warning;
            }
        } else {
            state.index.reset();
            state.scanning = false;
            state.libraryName.clear();
            state.colorHex.clear();
            state.identityMountPath.clear();
            if (!state.operationPending)
                state.status = QStringLiteral("Not mounted");
        }
        state.name = displayDeviceName(state.volumeLabel, state.libraryName);

        m_devices.insert(id, state);
        if (!m_deviceOrder.contains(id))
            m_deviceOrder.append(id);
        if (m_selectedDeviceId == id && wasMounted != mounted)
            emit selectedDeviceChanged();

        if (wasMounted && !mounted && m_selectedDeviceId == id) {
            m_selectedView = View::Device;
            m_viewTrackIds.clear();
            clearTrackRows();
            m_selectedViewName = state.name;
            setStatusMessage(state.status);
            emit currentNavigationChanged();
            emit currentTracksChanged();
        }
    }

    QStringList removed;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        const auto found = m_devices.constFind(id);
        if (found != m_devices.cend() && found->systemManaged && !present.contains(id))
            removed.append(id);
    }
    for (const QString& id : std::as_const(removed)) {
        const bool selected = m_selectedDeviceId == id;
        m_devices.remove(id);
        m_deviceOrder.removeAll(id);
        for (const auto& session : std::as_const(m_usbEditSessions))
            if (session->index->deviceId == id) session->attached.store(false);
        emit deviceRemoved(id);
        if (selected) {
            m_selectedDeviceId.clear();
            m_selectedView = View::Device;
            m_viewTrackIds.clear();
            clearTrackRows();
            m_selectedViewName = QStringLiteral("Devices");
            setStatusMessage(QStringLiteral("Device removed"));
            emit selectedDeviceChanged();
            emit currentNavigationChanged();
            emit currentTracksChanged();
        }
    }

    ++m_generation;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        const auto& state = m_devices[id];
        if (state.ready && state.kind != rekordbox::DeviceLibraryKind::GenericUsb
            && !state.index && !state.scanning && !state.operationPending) {
            queueIndex(id);
        }
    }
    publishDevices();
}

void DeviceLibraryManager::inspectTestMounts(const QStringList& mountPaths)
{
    inspectMountPaths(mountPaths);
}

void DeviceLibraryManager::inspectTestSystemDevices(const QVariantList& devices)
{
    QVector<SystemVolume> volumes;
    volumes.reserve(devices.size());
    for (const QVariant& value : devices) {
        const QVariantMap map = value.toMap();
        SystemVolume volume;
        volume.device = map.value(QStringLiteral("device")).toString().toUtf8();
        const QByteArray uuid = map.value(QStringLiteral("uuid")).toString().toUtf8();
        volume.stableIdentity = uuid.isEmpty() ? volume.device
                                               : QByteArrayLiteral("uuid:") + uuid;
        volume.name = map.value(QStringLiteral("name")).toString();
        volume.mountPath = map.value(QStringLiteral("mountPath")).toString();
        volume.fileSystemType = map.value(QStringLiteral("fileSystemType")).toString().toLatin1();
        volume.objectPath = map.value(QStringLiteral("objectPath")).toString();
        volume.driveObjectPath = map.value(QStringLiteral("driveObjectPath")).toString();
        volume.volumeReadOnly = map.value(QStringLiteral("volumeReadOnly")).toBool();
        volume.canPowerOff = map.value(QStringLiteral("canPowerOff")).toBool();
        volume.ejectable = map.value(QStringLiteral("ejectable")).toBool();
        volumes.append(std::move(volume));
    }
    applySystemVolumes(std::move(volumes));
}

void DeviceLibraryManager::inspectStorageVolumes(const QList<QStorageInfo>& volumes)
{
    QStringList roots;
    for (const QStorageInfo& storage : volumes) {
        if (!storage.isValid() || !storage.isReady())
            continue;
        const QString root = QDir::cleanPath(storage.rootPath());
        const bool rekordboxSignature = hasFile(
            root, QStringLiteral("PIONEER/rekordbox/export.pdb"))
            || hasFile(root, QStringLiteral("PIONEER/rekordbox/exportLibrary.db"));
        if (!rekordboxSignature && !hasFile(root, brockdj::engineusb::databasePath) && !likelyRemovableMount(root))
            continue;
        roots.append(root);

        const QString id = stableDeviceId(storage.device(), storage.displayName(),
                                          storage.fileSystemType(), root);
        DeviceState state;
        if (m_devices.contains(id))
            state = m_devices.value(id);
        state.id = id;
        state.volumeLabel = storage.displayName().trimmed().isEmpty()
            ? QFileInfo(root).fileName() : storage.displayName().trimmed();
        if (m_usbReadEnabled && state.identityMountPath != root) {
            const rekordbox::DeviceIdentity identity =
                rekordbox::DeviceIdentityReader{}.readReadOnly(root);
            state.libraryName = identity.name;
            state.colorHex = rekordbox::DeviceIdentityReader::colorHex(identity.color);
            state.identityMountPath = root;
        }
        state.name = displayDeviceName(state.volumeLabel, state.libraryName);
        state.mountPath = root;
        state.fileSystemType = QString::fromLatin1(storage.fileSystemType());
        state.ready = true;
        state.driveObjectPath = nativeRemovableDisk(storage);
        state.systemManaged = !state.driveObjectPath.isEmpty();
        state.volumeReadOnly = storage.isReadOnly();
        state.kind = detectLibrary(root, state.hasEngine);
        m_devices.insert(id, state);
        if (!m_deviceOrder.contains(id))
            m_deviceOrder.append(id);
    }

    QSet<QString> present;
    for (auto it = m_devices.cbegin(); it != m_devices.cend(); ++it) {
        if (roots.contains(it->mountPath))
            present.insert(it.key());
    }
    QStringList removed;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        if (!present.contains(id) && id != QStringLiteral("local-rb") && !id.startsWith(QLatin1String("link:")))
            removed.append(id);
    }
    for (const QString& id : removed) {
        m_devices.remove(id);
        m_deviceOrder.removeAll(id);
        for (const auto& session : std::as_const(m_usbEditSessions))
            if (session->index->deviceId == id) session->attached.store(false);
        emit deviceRemoved(id);
        if (m_selectedDeviceId == id) {
            m_selectedDeviceId.clear();
            m_selectedView = View::Device;
            m_viewTrackIds.clear();
            clearTrackRows();
            m_selectedViewName = QStringLiteral("Devices");
            setStatusMessage(QStringLiteral("Device removed"));
            emit selectedDeviceChanged();
            emit currentNavigationChanged();
            emit currentTracksChanged();
        }
    }
    ++m_generation;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        const auto& state = m_devices[id];
        if (state.kind != rekordbox::DeviceLibraryKind::GenericUsb
            && !state.index && !state.scanning) {
            queueIndex(id);
        }
    }
    publishDevices();
}

void DeviceLibraryManager::inspectMountPaths(const QStringList& paths)
{
    QSet<QString> present;
    for (const QString& path : paths) {
        const QFileInfo rootInfo(path);
        const QString root = rootInfo.canonicalFilePath();
        if (root.isEmpty() || !rootInfo.isDir())
            continue;

        const QString name = rootInfo.fileName().isEmpty()
            ? root : rootInfo.fileName();
        const QString id = stableDeviceId({}, name, QByteArrayLiteral("test"), root);
        DeviceState state;
        if (m_devices.contains(id))
            state = m_devices.value(id);
        state.id = id;
        state.volumeLabel = name;
        if (m_usbReadEnabled && state.identityMountPath != root) {
            const rekordbox::DeviceIdentity identity =
                rekordbox::DeviceIdentityReader{}.readReadOnly(root);
            state.libraryName = identity.name;
            state.colorHex = rekordbox::DeviceIdentityReader::colorHex(identity.color);
            state.identityMountPath = root;
        }
        state.name = displayDeviceName(state.volumeLabel, state.libraryName);
        state.mountPath = root;
        state.fileSystemType = QStringLiteral("test");
        state.ready = true;
        state.volumeReadOnly = !rootInfo.isWritable();
        state.kind = detectLibrary(root, state.hasEngine);
        m_devices.insert(id, state);
        present.insert(id);
        if (!m_deviceOrder.contains(id))
            m_deviceOrder.append(id);
    }

    QStringList removed;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        if (!present.contains(id) && id != QStringLiteral("local-rb") && !id.startsWith(QLatin1String("link:")))
            removed.append(id);
    }
    for (const QString& id : removed) {
        m_devices.remove(id);
        m_deviceOrder.removeAll(id);
        for (const auto& session : std::as_const(m_usbEditSessions))
            if (session->index->deviceId == id) session->attached.store(false);
        emit deviceRemoved(id);
        if (m_selectedDeviceId == id) {
            m_selectedDeviceId.clear();
            m_selectedView = View::Device;
            m_viewTrackIds.clear();
            clearTrackRows();
            m_selectedViewName = QStringLiteral("Devices");
            setStatusMessage(QStringLiteral("Device removed"));
            emit selectedDeviceChanged();
            emit currentNavigationChanged();
            emit currentTracksChanged();
        }
    }
    ++m_generation;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        const auto& state = m_devices[id];
        if (state.kind != rekordbox::DeviceLibraryKind::GenericUsb
            && !state.index && !state.scanning) {
            queueIndex(id);
        }
    }
    publishDevices();
}

void DeviceLibraryManager::mountDevice(const QString& deviceId)
{
#if defined(BROCKDJ_HAS_QT_DBUS)
    auto found = m_devices.find(deviceId);
    if (found == m_devices.end() || !found->systemManaged
        || found->systemObjectPath.isEmpty()) {
        setStatusMessage(QStringLiteral("This device cannot be mounted by BrockDJ"));
        return;
    }
    if (found->ready || found->operationPending)
        return;

    found->operationPending = true;
    found->status = QStringLiteral("Mounting…");
    setStatusMessage(found->status);
    publishDevices();

    auto* watcher = new QDBusPendingCallWatcher(
        deviceOperationCall(found->systemObjectPath, kFilesystemInterface,
                            QStringLiteral("Mount")), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, deviceId](QDBusPendingCallWatcher*) {
        const QDBusPendingReply<QString> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            finishDeviceOperation({deviceId}, false,
                                  operationError(QStringLiteral("Mount"), reply.error()));
            return;
        }
        finishDeviceOperation({deviceId}, true, QStringLiteral("Mounted"));
        refreshSystemVolumes();
    });
#else
    Q_UNUSED(deviceId)
    setStatusMessage(QStringLiteral("Mount is not available on this platform"));
#endif
}

void DeviceLibraryManager::ejectDevice(const QString& deviceId)
{
    const auto selected = m_devices.constFind(deviceId);
    if (selected == m_devices.cend() || !selected->systemManaged
        || selected->driveObjectPath.isEmpty() || !selected->ready) {
        setStatusMessage(QStringLiteral("This device is not mounted"));
        return;
    }
    if (selected->operationPending)
        return;

    auto operation = std::make_shared<EjectOperation>();
    operation->driveObjectPath = selected->driveObjectPath;
    operation->canPowerOff = selected->canPowerOff;
    operation->ejectable = selected->ejectable;
    for (const QString& id : std::as_const(m_deviceOrder)) {
        auto state = m_devices.find(id);
        if (state == m_devices.end() || !state->systemManaged
            || state->driveObjectPath != operation->driveObjectPath) {
            continue;
        }
        if (state->operationPending)
            return;
        operation->deviceIds.append(id);
        if (state->ready)
            operation->mountPaths.insert(id, state->mountPath);
        if (state->ready && !state->systemObjectPath.isEmpty())
            operation->fileSystemObjects.append(state->systemObjectPath);
    }
    if (operation->deviceIds.isEmpty()) {
        setStatusMessage(QStringLiteral("This device can no longer be ejected"));
        return;
    }

    for (const QString& id : std::as_const(operation->deviceIds)) {
        auto state = m_devices.find(id);
        if (state == m_devices.end())
            continue;
        state->operationPending = true;
        state->status = QStringLiteral("Preparing safe removal…");
        emit deviceEjectRequested(id);
    }
    setStatusMessage(QStringLiteral("Preparing safe removal…"));
    publishDevices();
    prepareEject(operation);
}

void DeviceLibraryManager::prepareEject(const std::shared_ptr<EjectOperation>& operation)
{
    bool ready = true;
    for (auto mount = operation->mountPaths.cbegin(); mount != operation->mountPaths.cend(); ++mount) {
        const auto state = m_devices.constFind(mount.key());
        if (state == m_devices.cend() || !state->ready || state->mountPath != mount.value()
            || state->driveObjectPath != operation->driveObjectPath) {
            finishEject(operation->deviceIds, false, QStringLiteral("The USB device changed before eject."));
            return;
        }
        ready &= !state->scanning && state->pendingAnalysisReads == 0;
        if (m_ejectGuard) {
            const auto check = m_ejectGuard(mount.key(), mount.value());
            if (check && !check->isEmpty()) {
                finishEject(operation->deviceIds, false, *check);
                return;
            }
            ready &= check.has_value();
        }
    }
    if (ready) {
        setStatusMessage(QStringLiteral("Ejecting USB device…"));
        continueEject(operation);
    } else if (operation->deadline.hasExpired()) {
        finishEject(operation->deviceIds, false,
            QStringLiteral("The USB device is still in use or the track could not be fully cached."));
    } else {
        QTimer::singleShot(250, this, [this, operation] { prepareEject(operation); });
    }
}

void DeviceLibraryManager::continueEject(const std::shared_ptr<EjectOperation>& operation)
{
    if (m_testEjectBackend) {
        const auto error = m_testEjectBackend(operation->driveObjectPath);
        finishEject(operation->deviceIds, error.isEmpty(),
                    error.isEmpty() ? QStringLiteral("Safe to remove") : error);
        return;
    }
#if defined(BROCKDJ_HAS_QT_DBUS)
    if (!operation->fileSystemObjects.isEmpty()) {
        const QString object = operation->fileSystemObjects.takeFirst();
        auto* watcher = new QDBusPendingCallWatcher(
            deviceOperationCall(object, kFilesystemInterface,
                                QStringLiteral("Unmount")), this);
        connect(watcher, &QDBusPendingCallWatcher::finished, this,
                [this, watcher, operation](QDBusPendingCallWatcher*) {
            const QDBusPendingReply<> reply = *watcher;
            watcher->deleteLater();
            if (reply.isError()) {
                finishEject(
                    operation->deviceIds, false,
                    operationError(QStringLiteral("Eject"), reply.error()));
                refreshSystemVolumes();
                return;
            }
            continueEject(operation);
        });
        return;
    }

    if (!operation->canPowerOff && !operation->ejectable) {
        finishEject(operation->deviceIds, true,
                              QStringLiteral("Safe to remove"));
        refreshSystemVolumes();
        return;
    }

    const QString method = operation->canPowerOff ? QStringLiteral("PowerOff")
                                                   : QStringLiteral("Eject");
    auto* watcher = new QDBusPendingCallWatcher(
        deviceOperationCall(operation->driveObjectPath, kDriveInterface, method), this);
    connect(watcher, &QDBusPendingCallWatcher::finished, this,
            [this, watcher, operation](QDBusPendingCallWatcher*) {
        const QDBusPendingReply<> reply = *watcher;
        watcher->deleteLater();
        if (reply.isError()) {
            finishEject(
                operation->deviceIds, false,
                operationError(QStringLiteral("Eject"), reply.error()));
            refreshSystemVolumes();
            return;
        }
        finishEject(operation->deviceIds, true,
                              QStringLiteral("Safe to remove"));
        refreshSystemVolumes();
    });
#elif defined(Q_OS_MACOS)
    auto* process = new QProcess(this);
    connect(process, &QProcess::finished, this, [this, process, operation](int code, QProcess::ExitStatus status) {
        const bool success = code == 0 && status == QProcess::NormalExit;
        finishEject(operation->deviceIds, success, success ? QStringLiteral("Safe to remove")
            : QStringLiteral("macOS refused safe removal: %1").arg(QString::fromUtf8(process->readAllStandardError()).trimmed()));
        process->deleteLater();
        refreshSystemVolumes();
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, operation](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        finishEject(operation->deviceIds, false, process->errorString());
        process->deleteLater();
    });
    process->start(QStringLiteral("/usr/sbin/diskutil"),
                   {QStringLiteral("eject"), operation->driveObjectPath});
#elif defined(Q_OS_WIN)
    auto* watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher, operation] {
        const auto error = watcher->result();
        watcher->deleteLater();
        finishEject(operation->deviceIds, error.isEmpty(),
                              error.isEmpty() ? QStringLiteral("Safe to remove") : error);
        refreshSystemVolumes();
    });
    watcher->setFuture(QtConcurrent::run(ejectWindowsDisk, operation->driveObjectPath.toULong()));
#else
    finishEject(operation->deviceIds, false, QStringLiteral("Safe USB removal is unavailable."));
#endif
}

void DeviceLibraryManager::finishEject(const QStringList& deviceIds, bool success, const QString& message)
{
    finishDeviceOperation(deviceIds, success, message);
    for (const auto& id : deviceIds)
        emit deviceEjectFinished(id, success);
}

void DeviceLibraryManager::finishDeviceOperation(const QStringList& deviceIds,
                                                  bool success,
                                                  const QString& message)
{
    if (!success)
        qWarning().noquote() << "[USB]" << message;
    for (const QString& id : deviceIds) {
        auto found = m_devices.find(id);
        if (found == m_devices.end())
            continue;
        found->operationPending = false;
        found->status = message;
    }
    setStatusMessage(message);
    publishDevices();
}

void DeviceLibraryManager::publishDevices()
{
    QVariantList view;
    view.reserve(m_deviceOrder.size());
    for (const QString& id : std::as_const(m_deviceOrder)) {
        const auto found = m_devices.constFind(id);
        if (found == m_devices.cend())
            continue;
        const DeviceState& state = found.value();
        const bool localRb = state.kind == rekordbox::DeviceLibraryKind::LocalRb;
        QVariantMap item;
        item.insert(QStringLiteral("localRb"), localRb);
        item.insert(QStringLiteral("locked"), localRb && state.localRbLocked);
        item.insert(QStringLiteral("id"), state.id);
        item.insert(QStringLiteral("name"), state.name);
        item.insert(QStringLiteral("volumeLabel"), state.volumeLabel);
        item.insert(QStringLiteral("libraryName"), state.libraryName);
        item.insert(QStringLiteral("color"), state.colorHex);
        item.insert(QStringLiteral("mountPath"), state.mountPath);
        item.insert(QStringLiteral("fileSystemType"), state.fileSystemType);
        item.insert(QStringLiteral("ready"), state.ready);
        item.insert(QStringLiteral("mounted"), state.ready);
        item.insert(QStringLiteral("readOnly"), !m_usbWriteAllowed->load() || state.volumeReadOnly
                    || state.kind == rekordbox::DeviceLibraryKind::EngineDj
                    || state.kind == rekordbox::DeviceLibraryKind::GenericUsb);
        item.insert(QStringLiteral("recoveryRequired"), !localRb && rekordbox::AnalysisWriter::hasPendingTransaction(state.mountPath));
        item.insert(QStringLiteral("readEnabled"), localRb || m_usbReadEnabled);
        item.insert(QStringLiteral("volumeReadOnly"), state.volumeReadOnly);
        item.insert(QStringLiteral("scanning"), state.scanning);
        item.insert(QStringLiteral("operationPending"), state.operationPending);
        item.insert(QStringLiteral("canMount"), state.systemManaged && !state.ready
                                                   && !state.operationPending);
        item.insert(QStringLiteral("canEject"), state.systemManaged && state.ready
                                                   && !state.operationPending);
        item.insert(QStringLiteral("actionLabel"), state.ready ? QStringLiteral("EJECT")
                                                                 : QStringLiteral("MOUNT"));
        const auto libraryKind = state.index ? state.index->kind : state.kind;
        item.insert(QStringLiteral("hasEngine"), state.ready && state.hasEngine);
        item.insert(QStringLiteral("link"), state.link);
        item.insert(QStringLiteral("linkInstance"), state.linkInstance);
        item.insert(QStringLiteral("libraryType"),
                    state.link ? QStringLiteral("brockLink") :
                    libraryKind == rekordbox::DeviceLibraryKind::EngineDj ? QStringLiteral("engineDj") :
                    localRb ? QStringLiteral("localRb") : libraryKind == rekordbox::DeviceLibraryKind::LegacyPdb
                        ? QStringLiteral("rekordboxLegacy")
                        : (libraryKind == rekordbox::DeviceLibraryKind::DeviceLibraryPlus
                               ? QStringLiteral("rekordboxDeviceLibraryPlus")
                               : QStringLiteral("genericUsb")));
        item.insert(QStringLiteral("libraryAvailable"), static_cast<bool>(state.index));
        item.insert(QStringLiteral("badge"),
                    state.link ? QStringLiteral("LINK") :
                    state.kind == rekordbox::DeviceLibraryKind::GenericUsb
                        ? QStringLiteral("USB") : QStringLiteral("LIBRARY"));
        item.insert(QStringLiteral("trackCount"), state.index ? state.index->tracks.size() : 0);
        item.insert(QStringLiteral("scanGeneration"), state.scanGeneration);
        item.insert(QStringLiteral("playlistCount"),
                    state.index ? state.index->playlists.size() : 0);
        item.insert(QStringLiteral("status"), state.status);
        view.append(item);
    }
    if (m_devicesView == view)
        return;
    m_devicesView = std::move(view);
    emit devicesChanged();
}

void DeviceLibraryManager::queueIndex(const QString& deviceId)
{
    if (!m_usbReadEnabled) return;
    auto found = m_devices.find(deviceId);
    if (found == m_devices.end() || found->kind == rekordbox::DeviceLibraryKind::GenericUsb
        || found->kind == rekordbox::DeviceLibraryKind::LocalRb)
        return;
    found->scanning = true;
    found->status = QStringLiteral("Scanning library…");
    WorkerTask task;
    task.kind = WorkerTask::Kind::Index;
    task.engineDj = found->kind == rekordbox::DeviceLibraryKind::EngineDj;
    task.generation = ++m_generation;
    found->scanGeneration = task.generation;
    task.deviceId = deviceId;
    task.mountPath = found->mountPath;
    {
        std::lock_guard lock(m_workerMutex);
        m_tasks.push_back(std::move(task));
    }
    m_workerCondition.notify_one();
    setBusy(true);
}

void DeviceLibraryManager::workerLoop(bool localBrowser)
{
    lowerDeviceWorkerPriority();
    auto& tasks = localBrowser ? m_localBrowserTasks : m_tasks;
    auto& condition = localBrowser ? m_localBrowserCondition : m_workerCondition;
    rekordbox::AnalysisCache analysisCache;
    struct MembershipCache {
        quint64 revision;
        quint64 playlistId;
        QVector<quint32> members;
    };
    std::optional<MembershipCache> membershipCache;
    for (;;) {
        WorkerTask task;
        {
            std::unique_lock lock(m_workerMutex);
            condition.wait(lock, [this, &tasks] {
                return m_workerStopping || !tasks.empty();
            });
            if (m_workerStopping && tasks.empty())
                return;
            task = std::move(tasks.front());
            tasks.pop_front();
        }

        QPointer<DeviceLibraryManager> safeThis(this);
        if (task.kind == WorkerTask::Kind::Edit || task.kind == WorkerTask::Kind::Recover) {
            const auto allowed = [flag = m_usbWriteAllowed, session = task.editSession] {
                return flag->load() && (!session || session->attached.load());
            };
            rekordbox::ReadResult writeResult;
            bool bpmEdited = false;
            if (task.kind == WorkerTask::Kind::Recover) {
                writeResult = rekordbox::AnalysisWriter{}.recover(task.mountPath, allowed);
            } else {
                rekordbox::Analysis desired;
                const auto decode = [](const QVariantList& values, rekordbox::CueKind kind) {
                    QVector<rekordbox::Cue> cues;
                    for (const auto& value : values) {
                        const auto map = value.toMap();
                        if (!map.value("set", true).toBool()) continue;
                        rekordbox::Cue cue;
                        cue.kind = kind;
                        cue.hotCueIndex = map.value("hotCueIndex", -1).toInt();
                        cue.positionSec = map.value("positionSec", -1).toDouble();
                        cue.loopEndSec = map.value("loopEndSec", -1).toDouble();
                        cue.label = map.value("label").toString();
                        cue.color = map.value("color").toString();
                        cues.append(cue);
                    }
                    return cues;
                };
                desired.hotCues = decode(task.changes.value("hotCues").toList(), rekordbox::CueKind::HotCue);
                desired.memoryCues = decode(task.changes.value("memoryCues").toList(), rekordbox::CueKind::MemoryCue);
                desired.loops = decode(task.changes.value("loops").toList(), rekordbox::CueKind::Loop);
                if (!task.changes.value("cuesModified", true).toBool())
                    desired = task.editSession->currentAnalysis;
                const qint64 offset = task.changes.value("gridOffsetMs").toLongLong();
                const int requestedBpm = task.changes.value("bpm100").toInt();
                const int targetBpm = requestedBpm > 0 && requestedBpm != task.editSession->bpm100 ? requestedBpm : 0;
                bpmEdited = targetBpm > 0;
                auto writeTrack = task.editSession->track;
                const double decodedDuration = task.changes.value("durationSec", writeTrack.durationSec).toDouble();
                // DeviceSQL stores whole seconds; the decoder's duration is
                // authoritative for cues/grid entries in the final fraction.
                const bool durationValid = std::isfinite(decodedDuration) && decodedDuration > 0
                    && decodedDuration <= 4'000'000
                    && (writeTrack.durationSec <= 0 || std::abs(decodedDuration - writeTrack.durationSec) <= 2.0);
                if (durationValid) writeTrack.durationSec = decodedDuration;
                rekordbox::AnalysisWriter::Result result;
                if (!durationValid) {
                    result.error = QStringLiteral("USB audio duration differs from its library; reload before editing");
                } else if (!allowed()) {
                    result.error = QStringLiteral("USB editing is disabled");
                } else {
                    // Full export validation (including coexisting legacy exports)
                    // is required for writes, not for playing a track.
                    const auto& root = task.editSession->index->mountPath;
                    const auto fresh = rekordbox::DeviceSource{}.readIndexReadOnly(root, task.deviceId);
                    if (!fresh.ok) {
                        result.error = fresh.error;
                    } else if (!fresh.index.metadataWriteRestriction.isEmpty()) {
                        result.error = fresh.index.metadataWriteRestriction;
                    } else {
                        const auto row = fresh.index.trackBySourceAwareId.constFind(writeTrack.sourceAwareId);
                        if (row == fresh.index.trackBySourceAwareId.cend()
                            || fresh.index.tracks.at(*row).audioPath != writeTrack.audioPath
                            || fresh.index.tracks.at(*row).analysisPath != writeTrack.analysisPath) {
                            result.error = QStringLiteral("USB track identity changed; reload before editing");
                        } else {
                            result = rekordbox::AnalysisWriter{}.write(root, writeTrack,
                                task.editSession->revision, desired,
                                offset - task.editSession->gridOffsetMs, allowed, targetBpm);
                        }
                    }
                }
                writeResult = result;
                if (result.ok) {
                    task.editSession->track.durationSec = writeTrack.durationSec;
                    task.editSession->revision = result.revision;
                    task.editSession->currentAnalysis = desired;
                    task.editSession->gridOffsetMs = offset;
                    if (targetBpm) task.editSession->bpm100 = targetBpm;
                    analysisCache.clear();
                }
            }
            QMetaObject::invokeMethod(this, [safeThis, task, writeResult, bpmEdited] {
                if (!safeThis) return;
                --safeThis->m_pendingUsbWrites;
                auto device = safeThis->m_devices.find(task.deviceId);
                if (device != safeThis->m_devices.end() && device->pendingAnalysisReads > 0)
                    --device->pendingAnalysisReads;
                const auto message = writeResult.ok ? QStringLiteral("USB metadata saved") : writeResult.error;
                safeThis->setStatusMessage(message);
                if (writeResult.ok && device != safeThis->m_devices.end()
                    && (bpmEdited || task.kind == WorkerTask::Kind::Recover))
                    safeThis->queueIndex(task.deviceId);
                safeThis->publishDevices();
                emit safeThis->usbEditsFinished(task.editSession ? task.editSession->token : QString{},
                                               task.sequence, writeResult.ok, message);
            }, Qt::QueuedConnection);
            continue;
        }
        if (task.kind == WorkerTask::Kind::RestoreAudio) {
            const auto result = rekordbox::AnalysisWriter::hasPendingTransaction(task.mountPath)
                ? rekordbox::ReadResult{false, tr("First restore the interrupted USB write in Settings.")}
                : rekordbox::DeviceSource{}.restoreAudioFilename(
                    task.mountPath, task.deviceId, task.trackId,
                    [this] { return m_usbWriteAllowed->load(); }, task.replacementAudioPath);
            QMetaObject::invokeMethod(this, [safeThis, task, result] {
                if (!safeThis)
                    return;
                --safeThis->m_pendingUsbWrites;
                auto device = safeThis->m_devices.find(task.deviceId);
                if (device != safeThis->m_devices.end() && device->mountPath == task.mountPath) {
                    if (device->pendingAnalysisReads > 0)
                        --device->pendingAnalysisReads;
                    if (result.ok)
                        safeThis->queueIndex(task.deviceId);
                }
                const QString message = result.ok
                    ? tr("Die Audiodatei liegt jetzt am erwarteten USB-Pfad. Die Quelldatei wurde behalten.\n\n%1").arg(result.error)
                    : result.error;
                safeThis->setStatusMessage(message);
                safeThis->publishDevices();
                emit safeThis->audioRestoreFinished(task.trackId, result.ok, message);
            }, Qt::QueuedConnection);
            continue;
        }
        if (task.kind == WorkerTask::Kind::LocalRbRows) {
            if (task.localPlaylist) {
                if (!membershipCache || membershipCache->revision != task.localRevision
                    || membershipCache->playlistId != task.localPlaylist->id) {
                    auto membership = rekordbox::LocalRbDatabase{}.readPlaylist(
                        task.index->mountPath, task.passphrase, *task.localPlaylist);
                    if (!membership.ok) {
                        QMetaObject::invokeMethod(this, [safeThis, generation = task.generation,
                                                index = task.index, status = membership.status,
                                                error = std::move(membership.error)] {
                            if (!safeThis || safeThis->m_selectedDeviceId != QStringLiteral("local-rb")
                                || generation != safeThis->m_localRbRowsGeneration
                                || safeThis->selectedIndex() != index)
                                return;
                            safeThis->m_localRbRetryPending =
                                status == rekordbox::LocalRbDatabase::Status::Busy
                                || status == rekordbox::LocalRbDatabase::Status::Inaccessible;
                            safeThis->setStatusMessage(error);
                            safeThis->setTrackRowsLoading(false);
                        }, Qt::QueuedConnection);
                        continue;
                    }
                    membershipCache = MembershipCache{task.localRevision, task.localPlaylist->id,
                                                      std::move(membership.members)};
                }
                task.viewTrackIds = membershipCache->members;
            }
            auto rows = selectTrackRows(task);
            bool sameOrder = task.previousRowIndex && rows.size() == task.previousRows.size();
            int firstChanged = rows.size();
            int lastChanged = -1;
            if (sameOrder) {
                for (int i = 0; i < rows.size(); ++i) {
                    if (rows.at(i)->sourceAwareId != task.previousRows.at(i)->sourceAwareId) {
                        sameOrder = false;
                        break;
                    }
                    if (rows.at(i) != task.previousRows.at(i) && *rows.at(i) != *task.previousRows.at(i)) {
                        firstChanged = std::min(firstChanged, i);
                        lastChanged = i;
                    }
                }
            }
            QMetaObject::invokeMethod(this, [safeThis, generation = task.generation,
                                              index = std::move(task.index), rows = std::move(rows),
                                              sameOrder, firstChanged, lastChanged]() mutable {
                if (!safeThis || safeThis->m_selectedDeviceId != QStringLiteral("local-rb")
                    || generation != safeThis->m_localRbRowsGeneration
                    || safeThis->selectedIndex() != index)
                    return;
                if (sameOrder)
                    safeThis->m_trackModel->updateLocalRows(std::move(index), std::move(rows),
                                                          firstChanged, lastChanged);
                else
                    safeThis->m_trackModel->replace({}, std::move(index), std::move(rows));
                safeThis->setStatusMessage(tr("%1 tracks").arg(safeThis->trackCount()));
                safeThis->setTrackRowsLoading(false);
                emit safeThis->currentTracksChanged();
            }, Qt::QueuedConnection);
            continue;
        }
        if (task.kind == WorkerTask::Kind::LocalRb) {
            membershipCache.reset();
            auto result = rekordbox::LocalRbDatabase{}.readOnly(task.mountPath, task.passphrase,
                                                                task.pathFrom, task.pathTo);
            const bool unchanged = result.ok && task.index
                && task.index->tracks == result.index.tracks && task.index->playlists == result.index.playlists;
            QMetaObject::invokeMethod(this, [safeThis, generation = task.generation,
                                              unchanged, path = task.mountPath,
                                              result = std::move(result)]() mutable {
                if (!safeThis || generation != safeThis->m_localRbGeneration) return;
                const auto id = QStringLiteral("local-rb");
                safeThis->m_localRbStatus = result.ok
                    ? tr("%1 · %2 tracks").arg(result.format).arg(result.index.tracks.size())
                    : result.error;
                const bool keepSnapshot = result.status == rekordbox::LocalRbDatabase::Status::Busy
                    || result.status == rekordbox::LocalRbDatabase::Status::Inaccessible;
                safeThis->m_localRbRetryPending = keepSnapshot;
                if (!keepSnapshot && safeThis->m_localRbRememberPending) {
                    safeThis->m_localRbRememberPending = false;
                    if (result.ok && result.format == QStringLiteral("SQLCipher 4"))
                        safeThis->rememberLocalRbKey();
                }
                if (result.ok) {
                    auto& state = safeThis->m_devices[id];
                    state.id = id;
                    state.name = tr("Local RB Library");
                    state.mountPath = result.index.mountPath;
                    state.kind = rekordbox::DeviceLibraryKind::LocalRb;
                    const bool wasReady = state.ready;
                    state.volumeReadOnly = state.ready = true;
                    state.localRbLocked = false;
                    state.status = safeThis->m_localRbStatus;
                    if (!unchanged)
                        state.index = std::make_shared<const rekordbox::DeviceIndex>(std::move(result.index));
                    if (!safeThis->m_deviceOrder.contains(id)) safeThis->m_deviceOrder.prepend(id);
                    if (safeThis->m_selectedDeviceId == id) {
                        if (!wasReady)
                            emit safeThis->selectedDeviceChanged();
                        if (!unchanged)
                            safeThis->refreshSelectedView(state, true);
                        else if (safeThis->m_selectedView == View::Playlist)
                            safeThis->rebuildCurrentTracks();
                    }
                } else if (result.status == rekordbox::LocalRbDatabase::Status::KeyRequired
                           || (result.status == rekordbox::LocalRbDatabase::Status::Invalid
                               && result.format == QStringLiteral("SQLCipher 4"))) {
                    auto& state = safeThis->m_devices[id];
                    const bool wasReady = state.ready;
                    state.id = id;
                    state.name = tr("Local RB Library");
                    state.mountPath = path;
                    state.kind = rekordbox::DeviceLibraryKind::LocalRb;
                    state.ready = false;
                    state.volumeReadOnly = state.localRbLocked = true;
                    state.index.reset();
                    state.status = safeThis->m_localRbStatus;
                    if (!safeThis->m_deviceOrder.contains(id)) safeThis->m_deviceOrder.prepend(id);
                    if (safeThis->m_selectedDeviceId == id) {
                        if (wasReady) {
                            safeThis->m_selectedView = View::Device;
                            safeThis->m_viewTrackIds.clear();
                            safeThis->clearTrackRows();
                            emit safeThis->selectedDeviceChanged();
                            emit safeThis->currentTracksChanged();
                            emit safeThis->currentNavigationChanged();
                        }
                        safeThis->setStatusMessage(state.status);
                    }
                } else if (!keepSnapshot) {
                    safeThis->m_devices.remove(id);
                    safeThis->m_deviceOrder.removeAll(id);
                    if (safeThis->m_selectedDeviceId == id) {
                        safeThis->m_selectedDeviceId.clear();
                        safeThis->m_viewTrackIds.clear();
                        safeThis->clearTrackRows();
                        safeThis->setStatusMessage(safeThis->m_localRbStatus);
                        emit safeThis->selectedDeviceChanged();
                        emit safeThis->currentTracksChanged();
                        emit safeThis->currentNavigationChanged();
                    }
                }
                safeThis->publishDevices();
                safeThis->updateLocalRbWatch();
                emit safeThis->localRbChanged();
            }, Qt::QueuedConnection);
            continue;
        }
        if (task.kind == WorkerTask::Kind::Index) {
            rekordbox::DeviceSource::Result result;
            if (m_usbReadAllowed.load())
                result = task.engineDj ? brockdj::engineusb::read(task.mountPath, task.deviceId)
                    : rekordbox::DeviceSource{}.readIndexReadOnly(task.mountPath, task.deviceId, false);
            else
                result.error = QStringLiteral("USB library reading is disabled");
            QMetaObject::invokeMethod(this,
                [safeThis, deviceId = task.deviceId, generation = task.generation,
                 result = std::move(result)]() mutable {
                    if (safeThis)
                        safeThis->applyIndexResult(std::move(deviceId), generation,
                                                   std::move(result));
                }, Qt::QueuedConnection);
            continue;
        }

        rekordbox::Track track;
        QByteArray editRevisionBefore;
        rekordbox::AnalysisReader::Result result;
        if (task.index && (task.index->kind == rekordbox::DeviceLibraryKind::LocalRb
                           || m_usbReadAllowed.load())) {
            const auto found = task.index->trackBySourceAwareId.constFind(task.trackId);
            if (found != task.index->trackBySourceAwareId.cend()) {
                track = task.index->tracks.at(*found);
                if (task.index->kind == rekordbox::DeviceLibraryKind::LocalRb) {
                    rekordbox::LocalRbDatabase::resolveMedia(task.index->mountPath, track);
                    if (track.analysisPath.isEmpty())
                        result.ok = true;
                    else
                        result = rekordbox::AnalysisReader{}.readRelatedReadOnly(
                            track.analysisPath, QFileInfo(task.index->mountPath).absoluteDir().filePath("share"));
                } else if (task.index->kind == rekordbox::DeviceLibraryKind::EngineDj) {
                    track.audioPath = brockdj::library::resolveContainedMediaPath(
                        task.index->mountPath, track.relativeAudioPath);
                    result.ok = true;
                } else {
                    rekordbox::DeviceSource::resolveTrackMedia(task.index->mountPath, track);
                    if (track.audioPathRecovered && task.index->conflictingFatAudioPaths.contains(track.audioPath)) {
                        track.audioPath.clear();
                        track.audioPathError = QStringLiteral("Several Rekordbox paths match the same FAT short-name MP3: %1")
                                                   .arg(track.relativeAudioPath);
                    }
                    if (!track.analysisPath.isEmpty()) {
                        if (task.allowEditSnapshot && !track.audioPathRecovered && m_usbWriteAllowed->load()) {
                            editRevisionBefore = rekordbox::AnalysisWriter::revision(task.index->mountPath, track);
                            // Writable sessions must not use an mtime-only cache:
                            // FAT timestamps can alias two different cue revisions.
                            result = rekordbox::DeviceSource{}.readAnalysisReadOnly(*task.index, task.trackId);
                        } else {
                            result = analysisCache.readReadOnly(task.index, task.trackId);
                        }
                    } else
                        result.ok = true;
                }
            } else {
                result.error = QStringLiteral("Rekordbox track disappeared from the device index");
            }
        } else {
            result.error = QStringLiteral("Rekordbox device index is unavailable");
        }
        auto session = std::make_shared<UsbEditSession>();
        session->token = QUuid::createUuid().toString(QUuid::WithoutBraces);
        session->deck = task.deckLetter;
        session->index = task.index;
        session->track = track;
        session->currentAnalysis = result.analysis;
        if (!result.analysis.beats.isEmpty())
            session->bpm100 = qRound(result.analysis.beats.front().bpm * 100);
        if (result.ok && m_usbWriteAllowed->load() && !editRevisionBefore.isEmpty()
            && editRevisionBefore == rekordbox::AnalysisWriter::revision(task.index->mountPath, track))
            session->revision = editRevisionBefore;
        QMetaObject::invokeMethod(this,
            [safeThis, deviceId = task.deviceId, generation = task.generation,
             editSession = std::move(session),
             deckLetter = task.deckLetter, track = std::move(track),
             sourceIndex = std::move(task.index),
             result = std::move(result)]() mutable {
                if (safeThis)
                    safeThis->applyAnalysisResult(std::move(deviceId), generation,
                                                  std::move(deckLetter), std::move(track),
                                                  std::move(sourceIndex),
                                                  std::move(result), std::move(editSession));
            }, Qt::QueuedConnection);
    }
}

void DeviceLibraryManager::applyIndexResult(QString deviceId, quint64 generation,
                                             rekordbox::DeviceSource::Result result)
{
    if (!m_usbReadEnabled) {
        auto device = m_devices.find(deviceId);
        if (device != m_devices.end()) device->scanning = false;
        publishDevices();
        setBusy(false);
        return;
    }
    auto found = m_devices.find(deviceId);
    if (found == m_devices.end()
        || found->scanGeneration != generation
        || (result.ok && found->mountPath != result.index.mountPath)) {
        bool anyScanning = false;
        for (auto it = m_devices.cbegin(); it != m_devices.cend(); ++it)
            anyScanning = anyScanning || it->scanning;
        setBusy(anyScanning);
        return;
    }
    found->scanning = false;
    if (!result.ok) {
        found->status = result.error;
        if (m_selectedDeviceId == deviceId)
            setStatusMessage(result.error);
    } else {
        found->index = std::make_shared<const rekordbox::DeviceIndex>(std::move(result.index));
        found->status = tr("%1 · %2 tracks · %3 playlists")
                            .arg(found->index->kind == rekordbox::DeviceLibraryKind::EngineDj ? tr("Engine DJ")
                                 : found->index->kind == rekordbox::DeviceLibraryKind::DeviceLibraryPlus
                                 ? tr("OneLibrary") : tr("Device Library"))
                            .arg(found->index->tracks.size())
                            .arg(found->index->playlists.size());
        if (!found->index->warning.isEmpty())
            found->status += QStringLiteral(" · ") + found->index->warning;
        if (m_selectedDeviceId == deviceId)
            refreshSelectedView(*found);
    }
    bool anyScanning = false;
    for (auto it = m_devices.cbegin(); it != m_devices.cend(); ++it)
        anyScanning = anyScanning || it->scanning;
    setBusy(anyScanning);
    publishDevices();
}

void DeviceLibraryManager::chooseDevice(const QString& deviceId)
{
    const auto found = m_devices.constFind(deviceId);
    if (found == m_devices.cend()) {
        setStatusMessage(QStringLiteral("Device is no longer available"));
        return;
    }
    ++m_localRbRowsGeneration;
    m_selectedDeviceId = deviceId;
    m_selectedView = View::Device;
    m_selectedViewName = found->name;
    m_viewTrackIds.clear();
    clearTrackRows();
    m_preservePlaylistOrder = false;
    emit selectedDeviceChanged();
    emit currentNavigationChanged();
    emit currentTracksChanged();
    setStatusMessage(found->index
                         ? QStringLiteral("Choose All Tracks or Playlists")
                         : found->status);
    // A linked library is only fetched when somebody opens it (and then only if it changed).
    if (found->link) {
        const QString instance = found->linkInstance;
        if (!found->index)
            setLinkLibraryStatus(instance, found->name, tr("Loading library…"));
        emit linkLibraryRefreshRequested(instance);
    }
}

void DeviceLibraryManager::linkLibraryUnchanged(const QString& instanceId)
{
    const QString deviceId = QStringLiteral("link:") + instanceId;
    auto found = m_devices.find(deviceId);
    if (found == m_devices.end() || !found->index)
        return;
    found->status = tr("%1 tracks").arg(found->index->tracks.size());
    publishDevices();
    if (m_selectedDeviceId == deviceId)
        setStatusMessage(QStringLiteral("Choose All Tracks or Playlists"));
}

std::shared_ptr<const rekordbox::DeviceIndex> DeviceLibraryManager::selectedIndex() const
{
    const auto found = m_devices.constFind(m_selectedDeviceId);
    return found == m_devices.cend() ? nullptr : found->index;
}

void DeviceLibraryManager::chooseTracks()
{
    const auto device = m_devices.constFind(m_selectedDeviceId);
    if (device == m_devices.cend() || !device->index)
        return;
    m_selectedView = View::Tracks;
    m_preservePlaylistOrder = false;
    m_sortField = QStringLiteral("title");
    m_sortAscending = true;
    emit sortChanged();
    refreshSelectedView(*device);
}

void DeviceLibraryManager::choosePlaylists()
{
    const auto device = m_devices.constFind(m_selectedDeviceId);
    if (device == m_devices.cend() || !device->index)
        return;
    m_selectedView = View::Playlists;
    m_preservePlaylistOrder = false;
    refreshSelectedView(*device);
}

void DeviceLibraryManager::choosePlaylist(const QString& playlistId)
{
    const auto device = m_devices.constFind(m_selectedDeviceId);
    bool ok = false;
    const quint64 id = playlistId.toULongLong(&ok);
    if (device == m_devices.cend() || !device->index || !ok)
        return;
    const auto& playlists = device->index->playlists;
    const auto playlist = std::ranges::find(playlists, id, &rekordbox::Playlist::id);
    if (playlist == playlists.cend() || playlist->folder)
        return;
    m_selectedView = View::Playlist;
    m_selectedPlaylistId = id;
    m_preservePlaylistOrder = true;
    m_sortField = QStringLiteral("playlistOrder");
    m_sortAscending = true;
    emit sortChanged();
    refreshSelectedView(*device);
}

void DeviceLibraryManager::chooseCategory(const QString& category, const QString& value)
{
    const auto device = m_devices.constFind(m_selectedDeviceId);
    if (device == m_devices.cend() || !device->index)
        return;
    m_selectedView = View::Category;
    m_selectedCategory = category;
    m_selectedCategoryValue = value;
    m_preservePlaylistOrder = false;
    refreshSelectedView(*device);
}

void DeviceLibraryManager::refreshSelectedView(const DeviceState& device, bool retainRows)
{
    const auto index = device.index;
    const bool localRb = index->kind == rekordbox::DeviceLibraryKind::LocalRb;
    const auto& playlists = index->playlists;
    m_viewTrackIds.clear();
    QString status;
    switch (m_selectedView) {
    case View::Device:
        m_selectedViewName = device.name;
        status = QStringLiteral("Choose All Tracks or Playlists");
        break;
    case View::Playlists:
        m_selectedViewName = QStringLiteral("Playlists");
        status = QStringLiteral("%1 playlists").arg(playlists.size());
        break;
    case View::Tracks:
        m_selectedViewName = QStringLiteral("All Tracks");
        if (localRb)
            break;
        m_viewTrackIds.reserve(index->tracks.size());
        for (const auto& track : index->tracks)
            m_viewTrackIds.append(track.id);
        break;
    case View::Playlist: {
        const auto playlist = std::ranges::find(playlists, m_selectedPlaylistId, &rekordbox::Playlist::id);
        if (playlist == playlists.cend() || playlist->folder) {
            status = tr("The selected playlist is no longer available");
        } else {
            m_selectedViewName = playlist->name;
            m_viewTrackIds = playlist->trackIds;
        }
        break;
    }
    case View::Category: {
        const QString wanted = normalized(m_selectedCategoryValue == QStringLiteral("(Unknown)")
            ? QString() : m_selectedCategoryValue);
        for (const auto& track : index->tracks) {
            QString field;
            if (m_selectedCategory == QStringLiteral("artist"))
                field = track.artist;
            else if (m_selectedCategory == QStringLiteral("album"))
                field = track.album;
            else if (m_selectedCategory == QStringLiteral("genre"))
                field = track.genre;
            else if (m_selectedCategory == QStringLiteral("folder"))
                field = QFileInfo(QDir::fromNativeSeparators(track.relativeAudioPath)).path();
            if (normalized(field) == wanted)
                m_viewTrackIds.append(track.id);
        }
        m_selectedViewName = m_selectedCategoryValue;
        break;
    }
    }
    emit currentNavigationChanged();
    if (status.isEmpty()) {
        if (localRb && !retainRows && trackCount()) {
            clearTrackRows();
            emit currentTracksChanged();
        }
        rebuildCurrentTracks();
    } else {
        ++m_localRbRowsGeneration;
        clearTrackRows();
        setStatusMessage(status);
        emit currentTracksChanged();
    }
}

void DeviceLibraryManager::setFilterText(const QString& text)
{
    const QString next = text.trimmed();
    if (m_filterText == next)
        return;
    m_filterText = next;
    emit filterTextChanged();
    rebuildCurrentTracks();
}

void DeviceLibraryManager::setSort(const QString& field, bool ascending)
{
    if (m_sortField == field && m_sortAscending == ascending)
        return;
    m_sortField = field;
    m_sortAscending = ascending;
    m_preservePlaylistOrder = field == QStringLiteral("playlistOrder");
    emit sortChanged();
    rebuildCurrentTracks();
}

void DeviceLibraryManager::toggleSort(const QString& field)
{
    setSort(field, m_sortField == field ? !m_sortAscending : true);
}

QVariantMap DeviceLibraryManager::trackMap(const rekordbox::Track& track,
                                           const QString& sourceId, const QString& mountPath)
{
    QVariantMap row;
    const bool localRb = track.sourceAwareId.startsWith(QLatin1String("local-rb:"));
    row.insert(QStringLiteral("trackId"), track.sourceAwareId);
    row.insert(QStringLiteral("sourceType"), track.sourceAwareId.startsWith(QLatin1String("engine:")) ? QStringLiteral("engineDj")
        : localRb ? QStringLiteral("localRb") : QStringLiteral("rekordboxDevice"));
    row.insert(QStringLiteral("sourceId"), sourceId);
    row.insert(QStringLiteral("title"), track.title);
    row.insert(QStringLiteral("artist"), track.artist);
    row.insert(QStringLiteral("album"), track.album);
    row.insert(QStringLiteral("genre"), track.genre);
    row.insert(QStringLiteral("comment"), track.comment);
    row.insert(QStringLiteral("durationSec"), track.durationSec);
    row.insert(QStringLiteral("bpm"), track.bpm);
    row.insert(QStringLiteral("key"), track.key);
    row.insert(QStringLiteral("bitrateKbps"), track.bitrateKbps);
    row.insert(QStringLiteral("rating"), track.rating);
    if (localRb) {
        row.insert(QStringLiteral("albumArtist"), track.albumArtist);
        row.insert(QStringLiteral("label"), track.label);
        row.insert(QStringLiteral("dateAdded"), track.dateAdded);
        row.insert(QStringLiteral("fileFormat"), track.fileFormat);
        row.insert(QStringLiteral("trackNumber"), track.trackNumber);
        row.insert(QStringLiteral("releaseYear"), track.releaseYear);
        row.insert(QStringLiteral("playCount"), track.playCount);
        row.insert(QStringLiteral("sampleRate"), track.sampleRate);
    }
    row.insert(QStringLiteral("trackColor"), track.color);
    row.insert(QStringLiteral("filePath"), track.audioPath);
    row.insert(QStringLiteral("artworkPath"), track.artworkPath);
    QString artworkUrl;
    if (!track.artworkPath.isEmpty()) {
        artworkUrl = QUrl::fromLocalFile(track.artworkPath).toString(QUrl::FullyEncoded);
    } else if (localRb && !mountPath.isEmpty() && !track.relativeArtworkPath.isEmpty()) {
        const auto encode = [](const QString& path) {
            return QString::fromLatin1(path.toUtf8().toBase64(QByteArray::Base64UrlEncoding
                                                            | QByteArray::OmitTrailingEquals));
        };
        artworkUrl = QStringLiteral("image://coverart/local-rb-file/")
            + encode(mountPath) + u'/' + encode(track.relativeArtworkPath);
    }
    row.insert(QStringLiteral("artworkUrl"), artworkUrl);
    row.insert(QStringLiteral("loadIssue"), track.audioPathError);
    const QString repairPath = localRb || mountPath.isEmpty() ? QString{}
        : rekordbox::DeviceSource::repairAudioRelativePath(mountPath, track.relativeAudioPath);
    if (!localRb)
        row.insert(QStringLiteral("expectedAudioPath"),
                   repairPath.isEmpty() ? track.relativeAudioPath : u'/' + repairPath);
    if (track.audioPathRecovered && !track.audioPath.isEmpty()) {
        auto exportedPath = track.relativeAudioPath;
        exportedPath.replace(QLatin1Char('\\'), QLatin1Char('/'));
        const bool fatShortName = track.audioPath.endsWith(QLatin1String(".mp0"), Qt::CaseInsensitive);
        row.insert(QStringLiteral("usbPathRecovery"), tr("%1\nExport: %2\nDatei: %3").arg(
            fatShortName ? tr("FAT short name") : tr("Matched by file name"),
            exportedPath.section(QLatin1Char('/'), -1),
            QFileInfo(track.audioPath).fileName()));
    }
    row.insert(QStringLiteral("isAnalyzed"), !track.analysisPath.isEmpty());
    row.insert(QStringLiteral("available"), !track.audioPath.isEmpty());
    return row;
}

void DeviceLibraryManager::rebuildCurrentTracks()
{
    const auto index = selectedIndex();
    if (!index) {
        if (trackCount() || trackRowsLoading()) {
            clearTrackRows();
            emit currentTracksChanged();
        }
        return;
    }
    if (m_selectedView == View::Device || m_selectedView == View::Playlists)
        return;
    WorkerTask task;
    task.index = index;
    task.deviceId = m_selectedDeviceId;
    task.mountPath = index->mountPath;
    task.viewTrackIds = m_viewTrackIds;
    task.allTracks = m_selectedView == View::Tracks
        && index->kind == rekordbox::DeviceLibraryKind::LocalRb;
    task.filter = m_filterText;
    task.sortField = m_sortField;
    task.sortAscending = m_sortAscending;
    task.preserveOrder = m_preservePlaylistOrder;
    if (index->kind == rekordbox::DeviceLibraryKind::LocalRb) {
        if (m_selectedView == View::Playlist) {
            const auto playlist = std::ranges::find(index->playlists, m_selectedPlaylistId,
                                                     &rekordbox::Playlist::id);
            if (playlist == index->playlists.end() || playlist->folder)
                return;
            task.localPlaylist = *playlist;
            task.passphrase = m_localRbPassphrase;
            task.localRevision = m_localRbGeneration;
        }
        task.kind = WorkerTask::Kind::LocalRbRows;
        task.generation = ++m_localRbRowsGeneration;
        m_trackModel->captureLocalRows(task);
        setTrackRowsLoading(true);
        {
            std::lock_guard lock(m_workerMutex);
            std::erase_if(m_localBrowserTasks, [](const WorkerTask& pending) {
                return pending.kind == WorkerTask::Kind::LocalRbRows;
            });
            m_localBrowserTasks.push_back(std::move(task));
        }
        m_localBrowserCondition.notify_one();
        return;
    }
    QVariantList rows;
    for (const auto* track : selectTrackRows(task))
        rows.append(trackMap(*track, task.deviceId, task.mountPath));
    m_trackModel->replace(std::move(rows));
    setStatusMessage(tr("%1 tracks").arg(trackCount()));
    emit currentTracksChanged();
}

QVector<const rekordbox::Track*> DeviceLibraryManager::selectTrackRows(const WorkerTask& task)
{
    const auto& index = task.index;
    QVector<const rekordbox::Track*> rows;
    rows.reserve(task.allTracks ? index->tracks.size() : task.viewTrackIds.size());
    const auto terms = brockdj::library::trackSearchTerms(task.filter);
    const auto appendIfMatching = [&](const rekordbox::Track& track) {
        if (!terms.isEmpty()) {
            const auto fileName = [&] {
                auto path = QStringView(track.relativeAudioPath);
                return path.sliced(std::max(path.lastIndexOf(u'/'), path.lastIndexOf(u'\\')) + 1).toString();
            };
            if (terms.size() == 1) {
                const auto& term = terms.front();
                const auto matches = [&](const QString& field) {
                    return !field.isEmpty() && brockdj::library::normalizeTrackSearch(field).contains(term);
                };
                if (!matches(track.title) && !matches(track.artist)
                    && !matches(track.album) && !matches(track.genre) && !matches(track.key)
                    && !matches(track.comment) && !matches(fileName()))
                    return;
            } else if (!brockdj::library::matchesTrackSearch(
                           {track.title, track.artist, track.album, track.genre, track.key,
                            track.comment, fileName()}, terms)) {
                return;
            }
        }
        rows.append(&track);
    };
    if (task.allTracks) {
        for (const auto& track : index->tracks)
            appendIfMatching(track);
    } else {
        for (quint32 id : task.viewTrackIds) {
            const auto found = index->trackById.constFind(id);
            if (found != index->trackById.cend())
                appendIfMatching(index->tracks.at(*found));
        }
    }

    if (!task.preserveOrder) {
        const QString field = task.sortField;
        const bool ascending = task.sortAscending;
        std::stable_sort(rows.begin(), rows.end(), [field, ascending](const auto* a, const auto* b) {
            int comparison = 0;
            if (field == QStringLiteral("bpm"))
                comparison = a->bpm < b->bpm ? -1 : (a->bpm > b->bpm ? 1 : 0);
            else if (field == QStringLiteral("duration") || field == QStringLiteral("time"))
                comparison = a->durationSec < b->durationSec ? -1
                    : (a->durationSec > b->durationSec ? 1 : 0);
            else if (field == QStringLiteral("rating"))
                comparison = a->rating - b->rating;
            else if (field == QStringLiteral("kbps"))
                comparison = a->bitrateKbps < b->bitrateKbps ? -1
                    : (a->bitrateKbps > b->bitrateKbps ? 1 : 0);
            else if (field == QStringLiteral("comment"))
                comparison = a->comment.localeAwareCompare(b->comment);
            else if (field == QStringLiteral("filePath"))
                comparison = a->relativeAudioPath.localeAwareCompare(b->relativeAudioPath);
            else if (field == QStringLiteral("key"))
                comparison = a->key.localeAwareCompare(b->key);
            else if (field == QStringLiteral("album"))
                comparison = a->album.localeAwareCompare(b->album);
            else if (field == QStringLiteral("genre"))
                comparison = a->genre.localeAwareCompare(b->genre);
            else if (field == QStringLiteral("artist"))
                comparison = a->artist.localeAwareCompare(b->artist);
            else
                comparison = a->title.localeAwareCompare(b->title);
            if (comparison == 0)
                comparison = a->title.localeAwareCompare(b->title);
            return ascending ? comparison < 0 : comparison > 0;
        });
    }
    return rows;
}

QVariantList DeviceLibraryManager::currentPlaylists() const
{
    return playlistsForDevice(m_selectedDeviceId);
}

QVariantList DeviceLibraryManager::playlistsForDevice(const QString& id) const
{
    QVariantList result;
    const auto device = m_devices.constFind(id);
    const auto index = device == m_devices.cend() ? nullptr : device->index;
    if (!index)
        return result;
    QHash<quint64, quint64> parents;
    for (const auto& playlist : index->playlists)
        parents.insert(playlist.id, playlist.parentId);
    result.reserve(index->playlists.size());
    for (const auto& playlist : index->playlists) {
        int depth = 0;
        quint64 parent = playlist.parentId;
        QSet<quint64> visited;
        while (parent != 0 && parents.contains(parent) && depth < 32
               && !visited.contains(parent)) {
            visited.insert(parent);
            parent = parents.value(parent);
            ++depth;
        }
        QVariantMap item;
        item.insert(QStringLiteral("id"), QString::number(playlist.id));
        item.insert(QStringLiteral("parentId"), playlist.parentId == 0
            ? QString() : QString::number(playlist.parentId));
        item.insert(QStringLiteral("sortOrder"), playlist.sortOrder);
        item.insert(QStringLiteral("name"), playlist.name);
        item.insert(QStringLiteral("folder"), playlist.folder);
        item.insert(QStringLiteral("depth"), depth);
        item.insert(QStringLiteral("trackCount"), index->kind == rekordbox::DeviceLibraryKind::LocalRb
            ? playlist.localTrackCount : playlist.trackIds.size());
        result.append(item);
    }
    return result;
}

QVariantList DeviceLibraryManager::currentArtists() const
{
    const auto index = selectedIndex();
    return index ? aggregateValues(*index, [](const auto& track) { return track.artist; })
                 : QVariantList{};
}

QVariantList DeviceLibraryManager::currentAlbums() const
{
    const auto index = selectedIndex();
    return index ? aggregateValues(*index, [](const auto& track) { return track.album; })
                 : QVariantList{};
}

QVariantList DeviceLibraryManager::currentGenres() const
{
    const auto index = selectedIndex();
    return index ? aggregateValues(*index, [](const auto& track) { return track.genre; })
                 : QVariantList{};
}

QVariantList DeviceLibraryManager::currentFolders() const
{
    const auto index = selectedIndex();
    return index ? aggregateValues(*index, [](const auto& track) {
        return QFileInfo(QDir::fromNativeSeparators(track.relativeAudioPath)).path();
    }) : QVariantList{};
}

QString DeviceLibraryManager::selectedDeviceName() const
{
    const auto found = m_devices.constFind(m_selectedDeviceId);
    return found == m_devices.cend() ? QString() : found->name;
}

bool DeviceLibraryManager::selectedDeviceReady() const
{
    const auto found = m_devices.constFind(m_selectedDeviceId);
    return found != m_devices.cend() && found->ready;
}

void DeviceLibraryManager::requestDeckLoad(const QString& sourceAwareTrackId,
                                            const QString& deckLetter)
{
    requestDeckLoad(sourceAwareTrackId, deckLetter, {});
}

void DeviceLibraryManager::requestDeckLoad(const QString& sourceAwareTrackId,
                                           const QString& deckLetter, DeckLoadCompletion completion)
{
    const auto fail = [this, &deckLetter, &completion](const QString& message) {
        setStatusMessage(message);
        if (completion)
            completion({}, message);
        else
            emit deckLoadFailed(deckLetter, message);
    };
    if (deckLetter.size() != 1 || deckLetter.front() < QLatin1Char('A') || deckLetter.front() > QLatin1Char('D')) {
        fail(tr("Invalid deck for external track load"));
        return;
    }
    const auto requestId = ++m_nextDeckLoad;
    m_latestDeckLoads.insert(deckLetter, requestId);
    if (auto previous = m_deckLoadCompletions.take(deckLetter)) {
        QMetaObject::invokeMethod(this, [previous = std::move(previous)] {
            previous({}, {});
        }, Qt::QueuedConnection);
    }
    if (sourceAwareTrackId.startsWith(QLatin1String("link:"))) {
        const auto linked = m_linkTracks.constFind(sourceAwareTrackId);
        if (linked == m_linkTracks.cend()) {
            fail(tr("The selected track is no longer in the linked library"));
            return;
        }
        if (completion)
            completion({}, tr("Tracks of linked players load through the deck"));
        setStatusMessage(tr("Fetching %1…").arg(QFileInfo(linked->second).fileName()));
        emit linkTrackRequested(linked->first, linked->second, deckLetter);
        return;
    }
    const bool localRb = sourceAwareTrackId.startsWith(QLatin1String("local-rb:"));
    const QString deviceId = localRb ? QStringLiteral("local-rb")
        : completion ? sourceAwareTrackId.section(u':', 1, -2) : m_selectedDeviceId;
    if (!localRb && !m_usbReadEnabled) {
        fail(QStringLiteral("USB library reading is disabled in Settings > USB"));
        return;
    }
    const auto chosen = m_devices.constFind(deviceId);
    if (!localRb && chosen != m_devices.cend() && rekordbox::AnalysisWriter::hasPendingTransaction(chosen->mountPath)) {
        fail(QStringLiteral("Interrupted USB edit: restore it in Settings > USB before loading"));
        return;
    }
    const auto device = m_devices.constFind(deviceId);
    const auto index = device == m_devices.cend() ? nullptr : device->index;
    if (!index || device == m_devices.cend() || device->operationPending) {
        fail(localRb ? tr("The Local RB Library is unavailable")
                     : tr("The USB device is unavailable or is being ejected"));
        return;
    }
    const auto track = index->trackBySourceAwareId.constFind(sourceAwareTrackId);
    if (track == index->trackBySourceAwareId.cend()) {
        fail(tr("The selected track is no longer in this library"));
        return;
    }
    if (completion)
        m_deckLoadCompletions.insert(deckLetter, std::move(completion));
    WorkerTask task;
    task.kind = WorkerTask::Kind::Analysis;
    task.generation = requestId;
    task.deviceId = deviceId;
    task.deckLetter = deckLetter;
    task.trackId = sourceAwareTrackId;
    task.index = index;
    task.allowEditSnapshot = !localRb && !device->volumeReadOnly && index->metadataWriteRestriction.isEmpty();
    {
        std::lock_guard lock(m_workerMutex);
        std::erase_if(m_tasks, [this, &deckLetter](const WorkerTask& pending) {
            if (pending.kind != WorkerTask::Kind::Analysis || pending.deckLetter != deckLetter)
                return false;
            auto device = m_devices.find(pending.deviceId);
            if (device != m_devices.end() && device->pendingAnalysisReads > 0)
                --device->pendingAnalysisReads;
            return true;
        });
        m_tasks.push_front(std::move(task));
    }
    auto mutableDevice = m_devices.find(deviceId);
    if (mutableDevice != m_devices.end())
        ++mutableDevice->pendingAnalysisReads;
    m_workerCondition.notify_one();
    setStatusMessage(tr("Reading track analysis…"));
    publishDevices();
}

void DeviceLibraryManager::applyAnalysisResult(
    QString deviceId, quint64 generation, QString deckLetter, rekordbox::Track track,
    std::shared_ptr<const rekordbox::DeviceIndex> sourceIndex,
    rekordbox::AnalysisReader::Result result,
    std::shared_ptr<UsbEditSession> editSession)
{
    auto device = m_devices.find(deviceId);
    if (device != m_devices.end() && device->pendingAnalysisReads > 0)
        --device->pendingAnalysisReads;
    publishDevices();
    if (m_latestDeckLoads.value(deckLetter) != generation)
        return;
    const auto completion = m_deckLoadCompletions.take(deckLetter);
    const auto fail = [&](const QString& message) {
        if (completion)
            completion({}, message);
        else
            emit deckLoadFailed(deckLetter, message);
    };
    // publishDevices can call navigation handlers synchronously.
    device = m_devices.find(deviceId);
    const bool localRb = deviceId == QStringLiteral("local-rb");
    if (device == m_devices.end() || !sourceIndex
        || (localRb ? device->mountPath != sourceIndex->mountPath : device->index != sourceIndex)) {
        fail(QStringLiteral("Device was removed during track load"));
        return;
    }
    if (device->operationPending) {
        fail(QStringLiteral("The USB device is being ejected"));
        return;
    }
    if (track.audioPath.isEmpty()) {
        const auto message = QStringLiteral("%1 — %2").arg(track.title,
            track.audioPathError.isEmpty() ? tr("The audio file is unavailable.") : track.audioPathError);
        setStatusMessage(message);
        fail(message);
        return;
    }
    if (!result.ok) {
        // Missing/corrupt external analysis must not block direct audio loading.
        setStatusMessage(result.error);
        result.analysis = {};
    }

    if (!localRb && !m_usbReadEnabled) {
        fail(QStringLiteral("USB library reading was disabled during load"));
        return;
    }
    if (editSession) {
        for (auto it = m_usbEditSessions.begin(); it != m_usbEditSessions.end();) {
            if (it.value()->deck == deckLetter) {
                it = m_usbEditSessions.erase(it);
            } else ++it;
        }
        m_usbEditSessions.insert(editSession->token, editSession);
    }
    QVariantMap request = trackMap(track, deviceId, sourceIndex->mountPath);
    request.insert(QStringLiteral("usbEditSession"),
                   editSession && !editSession->revision.isEmpty() ? editSession->token : QString{});
    request.insert(QStringLiteral("sourceId"), deviceId);
    request.insert(QStringLiteral("readOnlyExternal"), true);
    request.insert(QStringLiteral("analysisOrigin"), track.sourceAwareId.startsWith(QLatin1String("engine:")) ? QStringLiteral("engineDj")
        : localRb ? QStringLiteral("localRb") : QStringLiteral("rekordboxDevice"));
    QVariantList beats;
    beats.reserve(result.analysis.beats.size());
    for (const auto& beat : result.analysis.beats) {
        beats.append(QVariantMap{{QStringLiteral("positionSec"), beat.positionSec},
                                 {QStringLiteral("bpm"), beat.bpm},
                                 {QStringLiteral("beatInBar"), beat.beatInBar}});
    }
    auto cuesToVariant = [](const QVector<rekordbox::Cue>& cues) {
        QVariantList values;
        values.reserve(cues.size());
        for (const auto& cue : cues) {
            values.append(QVariantMap{{QStringLiteral("hotCueIndex"), cue.hotCueIndex},
                                      {QStringLiteral("positionSec"), cue.positionSec},
                                      {QStringLiteral("loopEndSec"), cue.loopEndSec},
                                      {QStringLiteral("label"), cue.label},
                                      {QStringLiteral("color"), cue.color}});
        }
        return values;
    };
    request.insert(QStringLiteral("beats"), beats);
    request.insert(QStringLiteral("hotCues"), cuesToVariant(result.analysis.hotCues));
    request.insert(QStringLiteral("memoryCues"), cuesToVariant(result.analysis.memoryCues));
    request.insert(QStringLiteral("loops"), cuesToVariant(result.analysis.loops));
    request.insert(QStringLiteral("waveformPreview"), result.analysis.waveformPreview);
    request.insert(QStringLiteral("waveformDetail"), result.analysis.waveformDetail.columns);
    request.insert(QStringLiteral("waveformDetailFormat"), static_cast<int>(result.analysis.waveformDetail.format));
    QVariantList phrases;
    phrases.reserve(result.analysis.phrases.size());
    const auto& grid = result.analysis.beats;
    for (const auto& phrase : result.analysis.phrases) {
        if (phrase.startBeat <= 0 || phrase.endBeat <= phrase.startBeat || phrase.endBeat > grid.size()) {
            phrases.clear();
            break;
        }
        const double start = grid.at(phrase.startBeat - 1).positionSec;
        const double end = grid.at(phrase.endBeat - 1).positionSec;
        if (end <= start) {
            phrases.clear();
            break;
        }
        phrases.append(QVariantMap{{QStringLiteral("startTime"), start},
                                   {QStringLiteral("endTime"), end},
                                   {QStringLiteral("label"), phrase.label},
                                   {QStringLiteral("colorHex"), phrase.color}});
    }
    request.insert(QStringLiteral("phrases"), phrases);
    setStatusMessage(result.analysis.beats.isEmpty()
        ? tr("Loading without an external beatgrid")
        : tr("External beatgrid ready"));
    if (completion)
        completion(request, {});
    else
        emit deckLoadReady(deckLetter, request);
}

void DeviceLibraryManager::setLinkLibrary(const QString& instanceId, const QString& name,
                                          const QVariantList& rows)
{
    const QString deviceId = QStringLiteral("link:") + instanceId;
    // Forget the track ids of the previous copy of this library.
    for (auto it = m_linkTracks.begin(); it != m_linkTracks.end();)
        it = it.value().first == instanceId ? m_linkTracks.erase(it) : std::next(it);
    auto index = std::make_shared<rekordbox::DeviceIndex>();
    index->deviceId = deviceId;
    index->kind = rekordbox::DeviceLibraryKind::GenericUsb;
    index->tracks.reserve(rows.size());
    quint32 next = 1;
    for (const QVariant& value : rows) {
        const QVariantMap row = value.toMap();
        const QString path = row.value(QStringLiteral("path")).toString();
        if (path.isEmpty())
            continue;
        rekordbox::Track track;
        track.id = next++;
        track.sourceAwareId = deviceId + u':' + QString::number(track.id);
        track.title = row.value(QStringLiteral("title")).toString();
        track.artist = row.value(QStringLiteral("artist")).toString();
        track.album = row.value(QStringLiteral("album")).toString();
        track.genre = row.value(QStringLiteral("genre")).toString();
        track.key = row.value(QStringLiteral("key")).toString();
        track.comment = row.value(QStringLiteral("comment")).toString();
        track.color = row.value(QStringLiteral("color")).toString();
        track.bpm = row.value(QStringLiteral("bpm")).toDouble();
        track.durationSec = row.value(QStringLiteral("durationSec")).toDouble();
        track.bitrateKbps = row.value(QStringLiteral("bitrateKbps")).toInt();
        track.rating = row.value(QStringLiteral("rating")).toInt();
        track.relativeAudioPath = path;
        if (track.title.isEmpty())
            track.title = QFileInfo(path).completeBaseName();
        m_linkTracks.insert(track.sourceAwareId, {instanceId, path});
        index->trackById.insert(track.id, index->tracks.size());
        index->trackBySourceAwareId.insert(track.sourceAwareId, index->tracks.size());
        index->tracks.append(std::move(track));
    }
    DeviceState state = m_devices.value(deviceId);
    state.id = deviceId;
    state.name = name;
    state.volumeLabel = name;
    state.link = true;
    state.linkInstance = instanceId;
    state.ready = true;
    state.systemManaged = false;
    state.volumeReadOnly = true;
    state.scanning = false;
    state.kind = rekordbox::DeviceLibraryKind::GenericUsb;
    state.index = index;
    state.status = tr("%1 tracks").arg(index->tracks.size());
    m_devices.insert(deviceId, state);
    if (!m_deviceOrder.contains(deviceId))
        m_deviceOrder.append(deviceId);
    publishDevices();
    if (m_selectedDeviceId == deviceId) {
        emit selectedDeviceChanged();
        refreshSelectedView(m_devices.value(deviceId), true);
    }
}

void DeviceLibraryManager::setLinkLibraryStatus(const QString& instanceId, const QString& name, const QString& status)
{
    const QString deviceId = QStringLiteral("link:") + instanceId;
    DeviceState state = m_devices.value(deviceId);
    state.id = deviceId;
    state.name = name;
    state.volumeLabel = name;
    state.link = true;
    state.linkInstance = instanceId;
    state.ready = true;
    state.systemManaged = false;
    state.volumeReadOnly = true;
    state.status = status;
    m_devices.insert(deviceId, state);
    if (!m_deviceOrder.contains(deviceId))
        m_deviceOrder.append(deviceId);
    publishDevices();
    if (m_selectedDeviceId == deviceId)
        setStatusMessage(status);
}

void DeviceLibraryManager::removeLinkLibrary(const QString& instanceId)
{
    const QString deviceId = QStringLiteral("link:") + instanceId;
    if (!m_devices.contains(deviceId))
        return;
    for (auto it = m_linkTracks.begin(); it != m_linkTracks.end();)
        it = it.value().first == instanceId ? m_linkTracks.erase(it) : std::next(it);
    const bool selected = m_selectedDeviceId == deviceId;
    m_devices.remove(deviceId);
    m_deviceOrder.removeAll(deviceId);
    publishDevices();
    emit deviceRemoved(deviceId);
    if (selected) {
        m_selectedDeviceId.clear();
        m_selectedView = View::Device;
        m_viewTrackIds.clear();
        clearTrackRows();
        m_selectedViewName = QStringLiteral("Devices");
        setStatusMessage(tr("The linked player left the network"));
        emit selectedDeviceChanged();
        emit currentNavigationChanged();
        emit currentTracksChanged();
    }
}

void DeviceLibraryManager::requestLinkSend(const QString& trackId, const QString& targetInstance, int targetSlot)
{
    const auto linked = m_linkTracks.constFind(trackId);
    if (linked == m_linkTracks.cend()) {
        setStatusMessage(tr("The selected track is no longer in the linked library"));
        return;
    }
    setStatusMessage(tr("Fetching %1…").arg(QFileInfo(linked->second).fileName()));
    emit linkSendRequested(linked->first, linked->second, targetInstance, targetSlot);
}

void DeviceLibraryManager::refreshLinkLibrary(const QString& deviceId)
{
    const auto found = m_devices.constFind(deviceId);
    if (found != m_devices.cend() && found->link)
        emit linkLibraryRefreshRequested(found->linkInstance);
}

void DeviceLibraryManager::setBusy(bool value)
{
    if (m_busy == value)
        return;
    m_busy = value;
    emit busyChanged();
}

void DeviceLibraryManager::setStatusMessage(QString value)
{
    if (m_statusMessage == value)
        return;
    m_statusMessage = std::move(value);
    emit statusMessageChanged();
}

void DeviceLibraryManager::setUsbLibraryAccess(bool readEnabled, bool writeEnabled)
{
    m_usbReadAllowed.store(readEnabled);
    m_usbWriteAllowed->store(readEnabled && writeEnabled);
    if (m_usbReadEnabled == readEnabled) { publishDevices(); return; }
    m_usbReadEnabled = readEnabled;
    if (!readEnabled) {
        for (const auto& session : std::as_const(m_usbEditSessions)) session->attached.store(false);
        m_usbEditSessions.clear();
        for (auto it = m_devices.begin(); it != m_devices.end(); ++it) {
            if (it->kind == rekordbox::DeviceLibraryKind::LocalRb || it->link) continue;
            it->index.reset();
            it->scanGeneration = ++m_generation;
            it->scanning = false;
            if (it->kind != rekordbox::DeviceLibraryKind::GenericUsb)
                it->status = QStringLiteral("USB library reading is disabled");
        }
        if (m_selectedDeviceId != QStringLiteral("local-rb")) {
            clearTrackRows();
            m_viewTrackIds.clear();
            emit currentTracksChanged();
            emit currentNavigationChanged();
            setStatusMessage(QStringLiteral("USB library reading is disabled"));
        }
    } else {
        for (const auto& id : std::as_const(m_deviceOrder)) queueIndex(id);
    }
    publishDevices();
}

void DeviceLibraryManager::configureLocalRb(bool enabled, bool automaticRefresh,
    const QString& path, const QString& from, const QString& to)
{
    const auto nextPath = path.trimmed().isEmpty() ? rekordbox::LocalRbDatabase::defaultPath()
        : QFileInfo(path.trimmed()).absoluteFilePath();
    const bool restoreKey = enabled && (!m_localRbEnabled || nextPath != m_localRbPath);
    ++m_localRbGeneration;
    if (!enabled || nextPath != m_localRbPath) {
        m_localRbPassphrase.clear();
        m_localRbRememberPending = false;
        m_localRbRemembered = false;
        m_localRbStorageError.clear();
        const auto id = QStringLiteral("local-rb");
        m_devices.remove(id);
        m_deviceOrder.removeAll(id);
        if (m_selectedDeviceId == id) {
            m_selectedDeviceId.clear();
            clearTrackRows();
            m_viewTrackIds.clear();
            emit selectedDeviceChanged();
            emit currentTracksChanged();
            emit currentNavigationChanged();
        }
        publishDevices();
    }
    m_localRbEnabled = enabled;
    m_localRbAuto = automaticRefresh;
    m_localRbRetryPending = false;
    m_localRbPath = nextPath;
    if (restoreKey)
        restoreLocalRbKey();
    m_localRbFrom = from.trimmed();
    m_localRbTo = QDir::isAbsolutePath(to) ? to : QString{};
    m_localRbDebounce.setSingleShot(true);
    m_localRbDebounce.setInterval(450);
    m_localRbPoll.setInterval(5000);
    connect(&m_localRbDebounce, &QTimer::timeout, this, &DeviceLibraryManager::refreshLocalRb, Qt::UniqueConnection);
    const auto changed = [this] {
        if (m_localRbAuto && m_localRbEnabled) m_localRbDebounce.start();
    };
    disconnect(&m_localRbWatch, nullptr, this, nullptr);
    connect(&m_localRbWatch, &QFileSystemWatcher::fileChanged, this, changed);
    connect(&m_localRbWatch, &QFileSystemWatcher::directoryChanged, this, changed);
    disconnect(&m_localRbPoll, nullptr, this, nullptr);
    connect(&m_localRbPoll, &QTimer::timeout, this, [this] {
        QByteArray revision;
        for (const auto& suffix : {QString{}, QStringLiteral("-wal")}) {
            const QFileInfo file(m_localRbPath + suffix);
            revision += QByteArray::number(file.exists()) + ':' + QByteArray::number(file.size())
                + ':' + QByteArray::number(file.lastModified().toMSecsSinceEpoch()) + ';';
        }
        if (revision != m_localRbRevision || m_localRbRetryPending) {
            m_localRbRevision = revision;
            refreshLocalRb();
        }
    });
    updateLocalRbWatch();
    if (enabled && automaticRefresh) m_localRbPoll.start();
    else m_localRbPoll.stop();
    if (enabled) refreshLocalRb();
    else {
        m_localRbStatus = tr("Disabled");
        emit localRbChanged();
    }
}

void DeviceLibraryManager::updateLocalRbWatch()
{
    const auto paths = m_localRbWatch.files() + m_localRbWatch.directories();
    if (!paths.isEmpty()) m_localRbWatch.removePaths(paths);
    if (!m_localRbEnabled || !m_localRbAuto) return;
    QDir directory = QFileInfo(m_localRbPath).absoluteDir();
    while (!directory.exists() && directory.cdUp()) {}
    QStringList watch{directory.absolutePath()};
    for (const auto& suffix : {QString{}, QStringLiteral("-wal")})
        if (QFileInfo::exists(m_localRbPath + suffix)) watch.append(m_localRbPath + suffix);
    m_localRbWatch.addPaths(watch);
}

void DeviceLibraryManager::refreshLocalRb()
{
    if (!m_localRbEnabled) return;
    if (!m_localBrowserWorker.joinable())
        m_localBrowserWorker = std::thread([this] { workerLoop(true); });
    WorkerTask task;
    task.kind = WorkerTask::Kind::LocalRb;
    task.generation = ++m_localRbGeneration;
    task.mountPath = m_localRbPath;
    task.passphrase = m_localRbPassphrase;
    task.pathFrom = m_localRbFrom;
    task.pathTo = m_localRbTo;
    if (const auto current = m_devices.constFind(QStringLiteral("local-rb")); current != m_devices.cend())
        task.index = current->index;
    {
        std::lock_guard lock(m_workerMutex);
        std::erase_if(m_localBrowserTasks, [](const WorkerTask& pending) {
            return pending.kind == WorkerTask::Kind::LocalRb;
        });
        m_localBrowserTasks.push_back(std::move(task));
    }
    m_localBrowserCondition.notify_one();
    m_localRbStatus = tr("Reading local library…");
    emit localRbChanged();
}

void DeviceLibraryManager::setLocalRbKeyDirectory(const QString& directory)
{
#ifdef Q_OS_UNIX
    if (QDir::isAbsolutePath(directory))
        m_localRbKeyDirectory = directory;
#else
    Q_UNUSED(directory);
#endif
}

QString DeviceLibraryManager::localRbKeyPath() const
{
    if (!localRbCanRemember() || m_localRbPath.isEmpty())
        return {};
    const auto id = QCryptographicHash::hash(m_localRbPath.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QDir(m_localRbKeyDirectory).filePath(QStringLiteral("local-rb-") + QString::fromLatin1(id)
                                                + QStringLiteral(".key"));
}

void DeviceLibraryManager::restoreLocalRbKey()
{
#ifdef Q_OS_UNIX
    const auto path = localRbKeyPath();
    if (path.isEmpty())
        return;
    const QFileInfo info(path);
    if (!info.exists() && !info.isSymLink())
        return;
    m_localRbRemembered = true;
    QFile file(path);
    constexpr auto shared = QFileDevice::ReadGroup | QFileDevice::WriteGroup | QFileDevice::ExeGroup
        | QFileDevice::ReadOther | QFileDevice::WriteOther | QFileDevice::ExeOther;
    if (info.isSymLink() || !info.isFile() || info.ownerId() != geteuid()
        || (info.permissions() & shared) || !file.open(QIODevice::ReadOnly)) {
        m_localRbStorageError = tr("The saved key is not a private, readable file.");
        return;
    }
    const auto key = file.read(4097);
    if (key.isEmpty() || key.size() > 4096 || key.contains('\0') || file.error() != QFileDevice::NoError) {
        m_localRbStorageError = tr("The saved key could not be read.");
        return;
    }
    m_localRbPassphrase = key;
#endif
}

void DeviceLibraryManager::rememberLocalRbKey()
{
    const auto path = localRbKeyPath();
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (path.isEmpty() || !QDir().mkpath(m_localRbKeyDirectory) || !file.open(QIODevice::WriteOnly)
        || !file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner)
        || file.write(m_localRbPassphrase) != m_localRbPassphrase.size() || !file.commit()) {
        m_localRbStorageError = tr("The key was accepted but could not be saved privately.");
        return;
    }
    m_localRbRemembered = true;
    m_localRbStorageError.clear();
}

void DeviceLibraryManager::forgetLocalRbKey()
{
    const auto path = localRbKeyPath();
    const QFileInfo info(path);
    if (!path.isEmpty() && (info.exists() || info.isSymLink()) && !QFile::remove(path)) {
        m_localRbStorageError = tr("The saved key could not be removed.");
        emit localRbChanged();
        return;
    }
    m_localRbRemembered = m_localRbRememberPending = false;
    m_localRbStorageError.clear();
    emit localRbChanged();
}

void DeviceLibraryManager::unlockLocalRb(const QString& passphrase, bool remember)
{
    m_localRbPassphrase = passphrase.toUtf8();
    m_localRbRememberPending = remember && localRbCanRemember()
        && !m_localRbPassphrase.isEmpty() && m_localRbPassphrase.size() <= 4096;
    refreshLocalRb();
}

void DeviceLibraryManager::requestUsbEdits(const QString& sessionId, quint64 sequence,
                                          const QVariantMap& changes)
{
    const auto session = m_usbEditSessions.value(sessionId);
    const auto reject = [&](const QString& message) {
        setStatusMessage(message);
        emit usbEditsFinished(sessionId, sequence, false, message);
    };
    if (!session || !session->attached.load() || !m_usbReadEnabled || !m_usbWriteAllowed->load()) {
        reject(QStringLiteral("USB editing is disabled or this track must be reloaded"));
        return;
    }
    auto device = m_devices.find(session->index->deviceId);
    if (device == m_devices.end() || !device->index || device->mountPath != session->index->mountPath
        || device->volumeReadOnly
        || device->operationPending || !device->ready) {
        reject(QStringLiteral("USB is unavailable, read-only or being ejected"));
        return;
    }
    const auto currentRow = device->index->trackBySourceAwareId.constFind(session->track.sourceAwareId);
    if (currentRow == device->index->trackBySourceAwareId.cend()
        || device->index->tracks.at(*currentRow).audioPath != session->track.audioPath
        || device->index->tracks.at(*currentRow).analysisPath != session->track.analysisPath) {
        reject(QStringLiteral("USB track identity changed; reload before editing"));
        return;
    }
    if (!device->index->metadataWriteRestriction.isEmpty()) {
        reject(device->index->metadataWriteRestriction);
        return;
    }
    WorkerTask task;
    task.kind = WorkerTask::Kind::Edit;
    task.deviceId = device->id;
    task.editSession = session;
    task.sequence = sequence;
    task.changes = changes;
    {
        std::lock_guard lock(m_workerMutex);
        // Keep only the latest complete snapshot waiting for this deck.
        for (auto it = m_tasks.begin(); it != m_tasks.end();) {
            if (it->kind == WorkerTask::Kind::Edit && it->editSession == session) {
                --m_pendingUsbWrites;
                --device->pendingAnalysisReads;
                it = m_tasks.erase(it);
            } else ++it;
        }
        m_tasks.push_back(std::move(task));
        ++m_pendingUsbWrites;
        ++device->pendingAnalysisReads;
    }
    m_workerCondition.notify_one();
    setStatusMessage(QStringLiteral("Saving USB cue/grid metadata…"));
    publishDevices();
}
void DeviceLibraryManager::restoreAudioFilename(const QString& trackId, const QUrl& replacement)
{
    if (!replacement.isEmpty() && !replacement.isLocalFile()) {
        emit audioRestoreFinished(trackId, false, tr("Choose an original file that is available locally."));
        return;
    }
    auto device = m_devices.find(m_selectedDeviceId);
    if (device != m_devices.end() && device->ready
        && (device->volumeReadOnly
            || !rekordbox::DeviceSource::isAudioRepairVolumeWritable(device->mountPath))) {
        emit audioRestoreFinished(trackId, false,
            tr("The USB drive is mounted read-only. It can only be written to once the operating system mounts it as writable."));
        return;
    }
    if (!m_usbWriteAllowed->load()) {
        emit audioRestoreFinished(trackId, false, tr("First enable USB write access in Settings."));
        return;
    }
    if (device == m_devices.end() || !device->index || !device->ready
        || device->operationPending || device->scanning
        || device->pendingAnalysisReads || !device->index->trackBySourceAwareId.contains(trackId)) {
        emit audioRestoreFinished(trackId, false, tr("Choose the affected track on an available, writable USB drive."));
        return;
    }

    WorkerTask task;
    task.kind = WorkerTask::Kind::RestoreAudio;
    task.deviceId = device->id;
    task.mountPath = device->mountPath;
    task.trackId = trackId;
    task.replacementAudioPath = replacement.toLocalFile();
    {
        std::lock_guard lock(m_workerMutex);
        m_tasks.push_back(std::move(task));
    }
    ++m_pendingUsbWrites;
    ++device->pendingAnalysisReads;
    m_workerCondition.notify_one();
    setStatusMessage(tr("Restoring USB file name…"));
    publishDevices();
}

void DeviceLibraryManager::recoverUsbEdits(const QString& deviceId)
{
    const auto device = m_devices.constFind(deviceId);
    if (!m_usbWriteAllowed->load() || device == m_devices.cend() || !device->ready
        || device->volumeReadOnly || device->pendingAnalysisReads || device->operationPending) {
        setStatusMessage(QStringLiteral("Enable USB editing and select an idle, writable device to restore an interrupted edit"));
        return;
    }
    WorkerTask task;
    task.kind = WorkerTask::Kind::Recover;
    task.deviceId = deviceId;
    task.mountPath = device->mountPath;
    {
        std::lock_guard lock(m_workerMutex);
        m_tasks.push_back(std::move(task));
    }
    ++m_pendingUsbWrites;
    ++m_devices[deviceId].pendingAnalysisReads;
    m_workerCondition.notify_one();
    publishDevices();
}
