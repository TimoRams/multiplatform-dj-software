#include "library/devices/rekordbox/RekordboxAnalysisWriter.h"
#include "library/devices/rekordbox/RekordboxLibraryBpmWriter.h"
#include "library/devices/rekordbox/RekordboxGridEdit.h"
#include "library/devices/rekordbox/RekordboxDeviceSource.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDateTime>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QSaveFile>
#include <QtEndian>
#include <QSet>
#include <QUuid>
#include <QDebug>

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

#ifdef Q_OS_UNIX
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#endif

namespace rekordbox {
namespace {
constexpr qint64 maxBytes = 128 * 1024 * 1024;
const QString journalName = QStringLiteral("PIONEER/.brockdj-usb-edit");

void require(bool valid, const char* error)
{
    if (!valid) throw std::runtime_error(error);
}
quint32 u32(const QByteArray& b, qsizetype p)
{
    require(p >= 0 && p + 4 <= b.size(), "Truncated analysis data");
    return qFromBigEndian<quint32>(b.constData() + p);
}
quint16 u16(const QByteArray& b, qsizetype p)
{
    require(p >= 0 && p + 2 <= b.size(), "Truncated analysis data");
    return qFromBigEndian<quint16>(b.constData() + p);
}
void put32(QByteArray& b, qsizetype p, quint32 value) { qToBigEndian(value, b.data() + p); }
void put16(QByteArray& b, qsizetype p, quint16 value) { qToBigEndian(value, b.data() + p); }
QByteArray hash(const QByteArray& b) { return QCryptographicHash::hash(b, QCryptographicHash::Sha256).toHex(); }
QByteArray readFile(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly), "Cannot read USB analysis file");
    require(file.size() >= 0 && file.size() <= maxBytes, "USB analysis file is too large");
    const auto bytes = file.readAll();
    require(bytes.size() == file.size() && file.error() == QFileDevice::NoError, "Incomplete USB analysis read");
    return bytes;
}
void syncDirectory(const QString& path)
{
#ifdef Q_OS_UNIX
    const auto name = QFile::encodeName(path);
    const int fd = ::open(name.constData(), O_RDONLY | O_DIRECTORY);
    require(fd >= 0, "Cannot open USB directory for synchronization");
    const int result = ::fsync(fd);
    ::close(fd);
    require(result == 0, "Cannot synchronize USB directory");
#else
    Q_UNUSED(path)
#endif
}
void saveFile(const QString& path, const QByteArray& bytes)
{
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    require(file.open(QIODevice::WriteOnly), "Cannot stage USB metadata; original files are unchanged");
    require(file.write(bytes) == bytes.size() && file.commit(), "Cannot commit USB metadata");
    syncDirectory(QFileInfo(path).absolutePath());
}
QByteArray rootIdentity(const QString& root)
{
#ifdef Q_OS_UNIX
    struct stat identity {};
    if (::stat(QFile::encodeName(root).constData(), &identity) != 0) return {};
    return QByteArray::number(quint64(identity.st_dev)) + ':' + QByteArray::number(quint64(identity.st_ino));
#else
    const QFileInfo info(root);
    return info.exists() ? info.canonicalFilePath().toUtf8() + ':' + QByteArray::number(info.birthTime().toMSecsSinceEpoch()) : QByteArray{};
#endif
}
QStringList sidecars(const QString& root, const Track& track)
{
    require(!QFileInfo(track.analysisPath).isSymLink(), "Symlinked analysis files are not writable");
    const auto dat = DeviceSource::resolveContainedPath(root, QDir(root).relativeFilePath(track.analysisPath));
    const auto analysisRoot = DeviceSource::resolveContainedPath(root, "PIONEER/USBANLZ", false);
    require(!dat.isEmpty() && !analysisRoot.isEmpty() && dat.startsWith(analysisRoot + '/')
            && dat.endsWith(".DAT", Qt::CaseInsensitive), "Analysis path is missing or outside the USB");
    const auto info = QFileInfo(dat);
    require(!info.isSymLink(), "Symlinked analysis files are not writable");
    const auto base = info.dir().filePath(info.completeBaseName());
    require(info.suffix() == "DAT", "Noncanonical analysis filename; USB writing refused");
    for (const auto& sibling : info.dir().entryInfoList({info.completeBaseName() + ".*"}, QDir::Files)) {
        const auto suffix = sibling.suffix();
        require((suffix == "DAT" || suffix == "EXT" || suffix == "2EX")
                && sibling.completeBaseName() == info.completeBaseName(),
                "Unknown or noncanonical analysis sidecar; USB writing refused");
    }
    QStringList result {dat};
    for (const auto& suffix : {QStringLiteral(".EXT"), QStringLiteral(".2EX")}) {
        const auto path = base + suffix;
        if (!QFileInfo::exists(path)) continue;
        const auto contained = DeviceSource::resolveContainedPath(root, QDir(root).relativeFilePath(path));
        require(!contained.isEmpty() && !QFileInfo(path).isSymLink(), "Analysis sidecar escapes the USB");
        result.append(contained);
    }
    return result;
}
QByteArray libraryRevision(const QString& root, const QHash<QString, QByteArray>& overrides = {})
{
    QCryptographicHash digest(QCryptographicHash::Sha256);
    for (const auto& name : {QStringLiteral("export.pdb"), QStringLiteral("exportExt.pdb"),
                             QStringLiteral("exportLibrary.db")}) {
        digest.addData(name.toUtf8());
        const auto relative = "PIONEER/rekordbox/" + name;
        const auto physical = QDir(root).filePath(relative);
        digest.addData(QFileInfo::exists(physical) ? "present" : "absent");
        if (!QFileInfo::exists(physical)) continue;
        const auto path = DeviceSource::resolveContainedPath(root, relative);
        require(!path.isEmpty(), "USB library index escapes the device");
        digest.addData(path.toUtf8());
        QFile file(path);
        require(file.open(QIODevice::ReadOnly) && file.size() <= 512 * 1024 * 1024,
                "Cannot verify USB library index");
        if (overrides.contains(path)) digest.addData(overrides.value(path));
        else require(digest.addData(&file), "Cannot hash USB library index");
        if (name.endsWith(".db"))
            for (const auto& suffix : {"-wal", "-journal"}) {
                const QFileInfo pending(path + suffix);
                require(!pending.exists() || pending.size() == 0, "USB export is still being modified");
            }
    }
    return digest.result();
}
struct Section { QByteArray bytes; };
QVector<Section> sections(const QByteArray& bytes)
{
    require(bytes.size() >= 12 && bytes.startsWith("PMAI") && u32(bytes, 8) == bytes.size(),
            "Unsupported analysis container");
    const auto header = u32(bytes, 4);
    require(header >= 12 && header <= bytes.size(), "Invalid analysis header");
    QVector<Section> result;
    for (qsizetype p = header; p < bytes.size();) {
        require(result.size() < 8192 && p + 12 <= bytes.size(), "Invalid analysis section count");
        const auto length = u32(bytes, p + 8), h = u32(bytes, p + 4);
        require(h >= 12 && length >= h && length <= bytes.size() - p, "Invalid analysis section length");
        result.append({bytes.mid(p, length)});
        p += length;
    }
    return result;
}
quint32 millis(double seconds, double duration)
{
    require(std::isfinite(seconds) && seconds >= 0 && seconds <= duration
            && seconds * 1000.0 < std::numeric_limits<quint32>::max(), "Cue time is outside the track");
    return static_cast<quint32>(std::llround(seconds * 1000.0));
}
QString entryKey(const QByteArray& entry, bool extended)
{
    const auto hot = u32(entry, 12);
    return hot ? QStringLiteral("h%1").arg(hot)
               : QStringLiteral("m%1:%2").arg(u32(entry, extended ? 20 : 32))
                     .arg(quint8(entry.at(extended ? 16 : 28)));
}
QString cueKey(const Cue& cue, double duration)
{
    return cue.hotCueIndex >= 0 ? QStringLiteral("h%1").arg(cue.hotCueIndex + 1)
        : QStringLiteral("m%1:%2").arg(millis(cue.positionSec, duration)).arg(cue.kind == CueKind::Loop ? 2 : 1);
}
QByteArray utf16(const QString& text)
{
    require(text.size() <= 1024 && !text.contains(QChar(0)), "Cue label is too long or contains a NUL");
    QByteArray result;
    if (text.isEmpty()) return result;
    for (auto c : text + QChar(0)) { result.append(char(c.unicode() >> 8)); result.append(char(c.unicode())); }
    return result;
}
int colorCode(quint32 rgb, bool hot)
{
    // Documented ANLZ palette indices (not a manufacturer UI/logo asset).
    // Keep exact RGB in the entry; approximate the separate fixed-palette code.
    struct Color { quint32 rgb; int hot, memory; };
    static constexpr Color colors[] {
        {0xff127b, 0x2d, 1}, {0xe62828, 0x2a, 2}, {0xffa000, 0x22, 3}, {0xe1aa00, 0x21, 4},
        {0x28e214, 0x16, 5}, {0x00e0ff, 0x09, 6}, {0x305aff, 0x01, 7}, {0xe637b4, 0x30, 8}
    };
    int best = std::numeric_limits<int>::max(), code = 0;
    for (const auto& color : colors) {
        int distance = 0;
        for (int shift : {0, 8, 16}) {
            const int delta = int((rgb >> shift) & 255) - int((color.rgb >> shift) & 255);
            distance += delta * delta;
        }
        if (distance < best) { best = distance; code = hot ? color.hot : color.memory; }
    }
    return code;
}
QByteArray cueSection(QByteArray original, bool extended, int listType,
                      const QVector<Cue>& desired, double duration)
{
    const int header = extended ? 20 : 24;
    const bool freshSection = original.isEmpty();
    QHash<QString, QByteArray> entries;
    if (!original.isEmpty()) {
        require(u32(original, 4) == header && u32(original, 12) == quint32(listType), "Unsupported cue-list header");
        const auto count = u16(original, extended ? 16 : 18);
        qsizetype pos = header;
        for (int i = 0; i < count; ++i) {
            require(pos + (extended ? 48 : 56) <= original.size(), "Unsupported short cue entry");
            const auto len = u32(original, pos + 8);
            require(len >= (extended ? 48u : 56u) && len <= original.size() - pos, "Invalid cue-entry length");
            auto entry = original.mid(pos, len);
            require(entry.startsWith(extended ? "PCP2" : "PCPT"), "Unsupported cue entry");
            require(quint8(entry.at(extended ? 16 : 28)) == 1 || quint8(entry.at(extended ? 16 : 28)) == 2,
                    "Unsupported cue-entry type");
            const auto key = entryKey(entry, extended);
            require(!entries.contains(key), "Ambiguous duplicate USB cue");
            entries.insert(key, entry);
            pos += len;
        }
        require(pos == original.size(), "Unsupported trailing cue-list data");
    } else {
        original = QByteArray(header, '\0');
        original.replace(0, 4, extended ? "PCO2" : "PCOB");
        put32(original, 4, header);
        put32(original, 12, listType);
    }
    QByteArray out = original.left(header);
    QVector<Cue> selected;
    for (const auto& cue : desired)
        if ((cue.hotCueIndex >= 0 ? 1 : 0) == listType) selected.append(cue);
    require(selected.size() <= (listType ? 8 : 64), "Too many cues for safe USB editing");
    std::sort(selected.begin(), selected.end(), [](const auto& a, const auto& b) {
        return a.hotCueIndex >= 0 ? a.hotCueIndex < b.hotCueIndex : a.positionSec < b.positionSec;
    });
    put16(out, extended ? 16 : 18, quint16(selected.size()));
    // memory_count is not fully understood; do not normalize an exporter's
    // existing value. The entry count at offset 18 is authoritative.
    if (!extended && freshSection && listType) put32(out, 20, 0xffffffffU);
    QSet<QString> seen;
    for (int i = 0; i < selected.size(); ++i) {
        const auto& cue = selected[i];
        require(cue.hotCueIndex >= -1 && cue.hotCueIndex < 8, "Unsupported hot-cue slot");
        const auto key = cueKey(cue, duration);
        require(!seen.contains(key), "Duplicate cue or hot-cue slot");
        seen.insert(key);
        auto entry = entries.value(key);
        const bool fresh = entry.isEmpty();
        if (fresh) {
            entry = QByteArray(extended ? 48 : 56, '\0');
            entry.replace(0, 4, extended ? "PCP2" : "PCPT");
            put32(entry, 4, extended ? 16 : 28);
            if (!extended) put32(entry, 20, 0x10000);
            else entry[29] = 1;
        }
        const bool loop = cue.kind == CueKind::Loop;
        const auto start = millis(cue.positionSec, duration);
        const auto end = loop ? millis(cue.loopEndSec, duration) : 0xffffffffU;
        require(!loop || end > start, "Loop end must follow loop start");
        const bool loopTimeChanged = fresh || u32(entry, extended ? 20 : 32) != start
            || u32(entry, extended ? 24 : 36) != end;
        put32(entry, 12, quint32(cue.hotCueIndex + 1));
        entry[extended ? 16 : 28] = loop ? 2 : 1;
        if (fresh) put16(entry, extended ? 18 : 30, 1000);
        put32(entry, extended ? 20 : 32, start);
        put32(entry, extended ? 24 : 36, end);
        if (extended) {
            const auto oldLength = fresh ? 0 : u32(entry, 40);
            require(oldLength <= entry.size() - 48 && (oldLength % 2) == 0, "Invalid cue comment");
            const auto comment = utf16(cue.label);
            // Preserve all opaque fields, including exporter-specific trailing data.
            auto suffix = entry.mid(44 + oldLength);
            require(suffix.size() >= 4, "Missing extended cue color");
            if (!cue.color.isEmpty()) {
                require(cue.color.size() == 7 && cue.color.startsWith('#'), "Unsupported cue color");
                bool valid = false;
                const auto rgb = cue.color.mid(1).toUInt(&valid, 16);
                require(valid, "Invalid cue color");
                const auto oldRgb = (quint32(quint8(suffix[1])) << 16)
                    | (quint32(quint8(suffix[2])) << 8) | quint8(suffix[3]);
                if (fresh || oldRgb != rgb) {
                    suffix[0] = char(colorCode(rgb, true));
                    if (cue.hotCueIndex < 0) entry[28] = char(colorCode(rgb, false));
                }
                suffix[1] = char(rgb >> 16); suffix[2] = char(rgb >> 8); suffix[3] = char(rgb);
            } else {
                for (int c = 0; c < 4; ++c) suffix[c] = 0;
                entry[28] = 0;
            }
            entry = entry.left(44) + comment + suffix;
            put32(entry, 40, comment.size());
            // A changed loop is expressed in time, never with a stale quantized length.
            if (!loop || loopTimeChanged) { put16(entry, 36, 0); put16(entry, 38, 0); }
        } else {
            if (!loop || fresh) put32(entry, 16, 0);
            put16(entry, 24, i == 0 ? 0xffff : quint16(i - 1));
            put16(entry, 26, i + 1 == selected.size() ? 0xffff : quint16(i + 1));
        }
        put32(entry, 8, entry.size());
        out += entry;
    }
    put32(out, 8, out.size());
    return out;
}
void clearQuantizedLoopLengths(QByteArray& section)
{
    // Preserve the loop's absolute audio range when changing the grid tempo.
    // A stored beat fraction may no longer describe that range.
    require(u32(section, 4) == 20, "Unsupported extended cue header for BPM editing");
    qsizetype offset = 20;
    const auto count = u16(section, 16);
    for (int i = 0; i < count; ++i) {
        const auto length = u32(section, offset + 8);
        require(length >= 44 && length <= section.size() - offset, "Unsupported loop entry for BPM editing");
        require(section.mid(offset, 4) == "PCP2", "Unsupported extended loop entry");
        if (quint8(section.at(offset + 16)) == 2) {
            put16(section, offset + 36, 0);
            put16(section, offset + 38, 0);
        }
        offset += length;
    }
    require(offset == section.size(), "Unsupported extended cue trailer");
}
void shiftTime(QByteArray& section, qsizetype offset, qint64 delta, double duration)
{
    const auto time = qint64(u32(section, offset)) + delta;
    require(time >= 0 && time <= qint64(std::llround(duration * 1000.0))
            && time < std::numeric_limits<quint32>::max(), "Grid shift would move beats outside the track");
    put32(section, offset, quint32(time));
}
QStringList cueValues(const Analysis& analysis)
{
    QStringList result;
    for (const auto* list : {&analysis.hotCues, &analysis.memoryCues, &analysis.loops})
        for (const auto& cue : *list)
            result.append(QStringLiteral("%1:%2:%3:%4:%5:%6").arg(int(cue.kind)).arg(cue.hotCueIndex)
                .arg(qRound64(cue.positionSec * 1000)).arg(qRound64(cue.loopEndSec * 1000))
                .arg(cue.label, cue.color.toUpper()));
    result.sort();
    return result;
}
void retireJournal(const QString& path)
{
    // Remove the active journal atomically before deleting backups. A power
    // failure during cleanup can then never leave a half-deleted recovery set.
    const auto retired = path + ".done-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    require(QDir().rename(path, retired), "Cannot finalize USB edit journal");
    syncDirectory(QFileInfo(path).absolutePath());
    if (!QDir(retired).removeRecursively())
        qWarning() << "Saved USB metadata; backup cleanup remains at" << retired;
}
QString journalPath(const QString& root)
{
    const auto parent = DeviceSource::resolveContainedPath(root, QStringLiteral("PIONEER"), false);
    require(!parent.isEmpty() && QFileInfo(parent).isDir()
            && parent == QFileInfo(QDir(root).filePath("PIONEER")).absoluteFilePath(),
            "USB library root is unavailable or aliased");
    const auto path = QDir(root).filePath(journalName);
    require(!QFileInfo(path).isSymLink(), "Unsafe USB edit journal path");
    return path;
}
} // namespace

bool AnalysisWriter::hasPendingTransaction(const QString& mountPath)
{
    return QFileInfo::exists(QDir(mountPath).filePath(journalName));
}
bool AnalysisWriter::isStaticGrid(const QVector<Beat>& beats)
{
    if (beats.size() < 2 || !std::isfinite(beats.front().bpm) || beats.front().bpm <= 0) return false;
    const double bpm = beats.front().bpm;
    for (qsizetype i = 0; i < beats.size(); ++i) {
        if (!std::isfinite(beats[i].positionSec) || beats[i].positionSec < 0
            || !std::isfinite(beats[i].bpm) || std::abs(beats[i].bpm - bpm) > 0.001
            || (i && std::abs(beats[i].positionSec - beats[i - 1].positionSec - 60.0 / bpm) > 0.0021))
            return false;
    }
    return true;
}
QByteArray AnalysisWriter::revision(const QString& root, const Track& track)
{
    try {
        QCryptographicHash hash(QCryptographicHash::Sha256);
        const auto identity = rootIdentity(root);
        if (identity.isEmpty()) return {};
        hash.addData(identity);
        hash.addData(libraryRevision(root));
        const QFileInfo audio(track.audioPath);
        if (!audio.isFile() || audio.canonicalFilePath().isEmpty()) return {};
        hash.addData(audio.canonicalFilePath().toUtf8());
        hash.addData(QByteArray::number(audio.size()));
        hash.addData(QByteArray::number(audio.lastModified().toMSecsSinceEpoch()));
        hash.addData(QByteArray::number(audio.metadataChangeTime().toMSecsSinceEpoch()));
#ifdef Q_OS_UNIX
        struct stat audioIdentity {};
        if (::stat(QFile::encodeName(track.audioPath).constData(), &audioIdentity) != 0) return {};
        hash.addData(QByteArray::number(quint64(audioIdentity.st_dev)));
        hash.addData(QByteArray::number(quint64(audioIdentity.st_ino)));
#ifdef Q_OS_MACOS
        hash.addData(QByteArray::number(qint64(audioIdentity.st_mtimespec.tv_nsec)));
        hash.addData(QByteArray::number(qint64(audioIdentity.st_ctimespec.tv_nsec)));
#else
        hash.addData(QByteArray::number(qint64(audioIdentity.st_mtim.tv_nsec)));
        hash.addData(QByteArray::number(qint64(audioIdentity.st_ctim.tv_nsec)));
#endif
#endif
        for (const auto& path : sidecars(root, track)) {
            hash.addData(path.toUtf8());
            hash.addData(readFile(path));
        }
        return hash.result().toHex();
    } catch (...) { return {}; }
}

ReadResult AnalysisWriter::recover(const QString& root, const std::function<bool()>& authorized) const
{
    ReadResult result;
    const auto identity = rootIdentity(root);
    const auto stillAuthorized = [&] {
        return !identity.isEmpty() && rootIdentity(root) == identity && authorized && authorized()
            && rootIdentity(root) == identity;
    };
    try {
        require(stillAuthorized(), "USB editing is disabled or the device changed");
        const auto dir = journalPath(root);
        if (!QFileInfo::exists(dir)) { result.ok = true; return result; }
        QLockFile lock(QDir(root).filePath("PIONEER/.brockdj-usb-write.lock"));
        require(lock.tryLock(0), "Another process is editing this USB");
        if (!QFileInfo::exists(QDir(dir).filePath("manifest.json"))) {
            require(!QFileInfo::exists(QDir(dir).filePath("committed")), "USB journal needs manual recovery");
            retireJournal(dir);
            result.ok = true;
            return result;
        }
        const auto doc = QJsonDocument::fromJson(readFile(QDir(dir).filePath("manifest.json")));
        require(doc.isObject() && doc.object().value("version").toInt() == 1, "USB edit journal needs manual recovery");
        const auto records = doc.object().value("files").toArray();
        require(!records.isEmpty() && records.size() <= 6, "Invalid USB edit journal");
        const bool committed = QFileInfo::exists(QDir(dir).filePath("committed"));
        struct Restore { QString path; QByteArray bytes, expected; };
        QVector<Restore> restores;
        for (int i = 0; i < records.size(); ++i) {
            const auto record = records[i].toObject();
            const auto path = DeviceSource::resolveContainedPath(root, record.value("path").toString());
            const auto relative = QDir(root).relativeFilePath(path);
            const bool analysisTarget = path.contains("/PIONEER/USBANLZ/")
                && (path.endsWith(".DAT") || path.endsWith(".EXT") || path.endsWith(".2EX"));
            const bool indexTarget = relative == "PIONEER/rekordbox/export.pdb"
                || relative == "PIONEER/rekordbox/exportExt.pdb"
                || relative == "PIONEER/rekordbox/exportLibrary.db";
            require(!path.isEmpty() && (analysisTarget || indexTarget), "Unsafe recovery target");
            const auto current = hash(readFile(path));
            const auto oldHash = record.value("old").toString().toLatin1();
            const auto newHash = record.value("new").toString().toLatin1();
            require(current == oldHash || current == newHash, "USB changed since interrupted edit; recovery refused");
            const auto backupPath = QDir(dir).filePath(QString::number(i) + ".bak");
            require(QFileInfo(backupPath).canonicalFilePath().startsWith(QFileInfo(dir).canonicalFilePath() + '/'),
                    "Unsafe USB backup path");
            auto backup = readFile(backupPath);
            require(hash(backup) == oldHash, "USB edit backup is damaged");
            if (!committed && current != oldHash) restores.append({path, std::move(backup), current});
            if (committed) require(current == newHash, "Committed USB metadata changed externally");
        }
        for (const auto& restore : restores) {
            require(stillAuthorized(), "USB editing was disabled or the device changed during recovery");
            require(QFileInfo(restore.path).canonicalFilePath() == restore.path
                    && hash(readFile(restore.path)) == restore.expected, "USB changed during recovery");
            saveFile(restore.path, restore.bytes);
            require(hash(readFile(restore.path)) == hash(restore.bytes), "USB recovery verification failed");
        }
        require(stillAuthorized(), "USB device changed during recovery");
        retireJournal(dir);
        result.ok = true;
    } catch (const std::exception& error) { result.error = QString::fromUtf8(error.what()); }
    return result;
}

AnalysisWriter::Result AnalysisWriter::write(const QString& root, const Track& track,
    const QByteArray& expectedRevision, const Analysis& desired, qint64 gridDeltaMs,
    const std::function<bool()>& authorized, int bpm100) const
{
    Result result;
    const auto identity = rootIdentity(root);
    const auto stillAuthorized = [&] {
        return !identity.isEmpty() && rootIdentity(root) == identity && authorized && authorized()
            && rootIdentity(root) == identity;
    };
    bool journalCreated = false;
    QString dir;
    try {
        require(stillAuthorized(), "USB editing is disabled");
        require(!hasPendingTransaction(root), "Interrupted USB edit: restore it in USB settings before continuing");
        dir = journalPath(root);
        QLockFile lock(QDir(root).filePath("PIONEER/.brockdj-usb-write.lock"));
        require(lock.tryLock(0), "Another process is editing this USB");
        require(!expectedRevision.isEmpty() && revision(root, track) == expectedRevision,
                "USB analysis changed externally; reload the track before saving");
        const auto indexRevision = libraryRevision(root);
        const auto current = AnalysisReader{}.readRelatedReadOnly(track.analysisPath, root);
        require(current.ok && current.error.isEmpty(), "Cannot validate existing USB analysis");
        require(current.analysis.hotCues.size() <= 8 && current.analysis.memoryCues.size() <= 32
                && current.analysis.loops.size() <= 8, "This track has more cues than USB editing supports");
        QSet<int> existingHotSlots;
        for (const auto* list : {&current.analysis.hotCues, &current.analysis.loops})
            for (const auto& cue : *list) {
                if (cue.hotCueIndex < 0 && cue.kind == CueKind::Loop) continue;
                require(cue.hotCueIndex >= 0 && cue.hotCueIndex < 8, "Unsupported hot-cue slot");
                require(!existingHotSlots.contains(cue.hotCueIndex), "Cue sidecars disagree about a hot-cue slot");
                existingHotSlots.insert(cue.hotCueIndex);
            }
        const bool bpmChanged = bpm100 > 0 && (current.analysis.beats.isEmpty()
            || bpm100 != qRound(current.analysis.beats.front().bpm * 100));
        if (gridDeltaMs || bpmChanged)
            require(isStaticGrid(current.analysis.beats), "Dynamic grids cannot be edited");
        QVector<Beat> retimed;
        if (bpmChanged) {
            const auto edit = retimeStaticGrid(current.analysis.beats, bpm100, track.durationSec, gridDeltaMs);
            require(edit.ok, "Unsupported static USB BPM edit");
            retimed = edit.beats;
        }
        const bool cuesChanged = cueValues(current.analysis) != cueValues(desired);
        if (!cuesChanged && !gridDeltaMs && !bpmChanged) {
            result.ok = true; result.revision = expectedRevision; return result;
        }
        QVector<Cue> cues = desired.hotCues;
        cues += desired.memoryCues; cues += desired.loops;
        require(cues.size() <= 48, "Too many USB cues");
        QVector<MetadataReplacement> files;
        QHash<QString, QByteArray> finalHashes;
        const auto sourcePaths = sidecars(root, track);
        if (cuesChanged && std::none_of(sourcePaths.begin(), sourcePaths.end(),
                [](const QString& path) { return path.endsWith(".EXT"); })) {
            for (const auto& cue : cues)
                require(cue.label.isEmpty() && cue.color.isEmpty(),
                        "This USB has no extended cue file; labels and colors cannot be saved");
        }
        bool sawPrimaryGrid = false;
        for (const auto& path : sourcePaths) {
            const auto before = readFile(path);
            auto tags = sections(before);
            QByteArray after = before.left(u32(before, 4));
            QSet<QString> cueTags;
            bool containsCueTags = false;
            bool pathVerified = false;
            for (auto& tag : tags) {
                auto& bytes = tag.bytes;
                const auto type = bytes.left(4);
                if (type == "PPTH") {
                    const auto length = u32(bytes, 12);
                    require(length >= 2 && length % 2 == 0 && 16 + qint64(length) <= bytes.size(),
                            "Unsupported audio-path tag");
                    QString audioPath;
                    for (quint32 p = 16; p + 2 < 16 + length; p += 2) audioPath += QChar(u16(bytes, p));
                    require(DeviceSource::resolveContainedPath(root, audioPath) == QFileInfo(track.audioPath).canonicalFilePath()
                            && !track.audioPath.isEmpty(), "Analysis belongs to a different audio file");
                    pathVerified = true;
                    after += bytes;
                    continue;
                }
                if (type == "PCOB" || type == "PCO2") {
                    const auto listType = u32(bytes, 12);
                    require(listType <= 1, "Unsupported cue-list type");
                    const auto key = QString::fromLatin1(type) + QString::number(listType);
                    require(!cueTags.contains(key), "Duplicate cue section");
                    cueTags.insert(key);
                    if (cuesChanged)
                        bytes = cueSection(bytes, type == "PCO2", int(listType), cues, track.durationSec);
                    if (bpmChanged && type == "PCO2") clearQuantizedLoopLengths(bytes);
                    containsCueTags = true;
                } else if ((gridDeltaMs || bpmChanged) && type == "PQTZ") {
                    require(u32(bytes, 4) == 24 && bytes.size() == 24 + qint64(u32(bytes, 20)) * 8,
                            "Unsupported primary grid layout");
                    if (bpmChanged) {
                        bytes = bytes.left(24);
                        put32(bytes, 20, retimed.size());
                        for (const auto& beat : retimed) {
                            const auto offset = bytes.size();
                            bytes.resize(offset + 8);
                            put16(bytes, offset, quint16(beat.beatInBar));
                            put16(bytes, offset + 2, quint16(bpm100));
                            put32(bytes, offset + 4, quint32(qRound64(beat.positionSec * 1000)));
                        }
                        put32(bytes, 8, bytes.size());
                    } else {
                        for (quint32 i = 0; i < u32(bytes, 20); ++i)
                            shiftTime(bytes, 28 + qsizetype(i) * 8, gridDeltaMs, track.durationSec);
                    }
                    sawPrimaryGrid = true;
                } else if ((gridDeltaMs || bpmChanged) && type == "PQT2") {
                    require(u32(bytes, 4) == 56 && bytes.size() >= 56
                            && bytes.size() == 56 + qint64(u32(bytes, 40)) * 2,
                            "Unsupported extended grid layout");
                    if (u32(bytes, 40)) {
                        const auto tempo = quint16(std::llround(current.analysis.beats.front().bpm * 100));
                        require(u16(bytes, 26) == tempo && u16(bytes, 34) == tempo,
                                "Extended grid does not match the static primary grid");
                        if (bpmChanged) {
                            const char flags = bytes.at(57);
                            for (quint32 i = 0; i < u32(bytes, 40); ++i)
                                require(bytes.at(57 + qsizetype(i) * 2) == flags,
                                        "BPM editing refuses unsupported variable extended-grid flags");
                            bytes = bytes.left(56);
                            put16(bytes, 24, quint16(retimed.front().beatInBar));
                            put16(bytes, 26, quint16(bpm100));
                            put32(bytes, 28, quint32(qRound64(retimed.front().positionSec * 1000)));
                            put16(bytes, 32, quint16(retimed.back().beatInBar));
                            put16(bytes, 34, quint16(bpm100));
                            put32(bytes, 36, quint32(qRound64(retimed.back().positionSec * 1000)));
                            put32(bytes, 40, retimed.size());
                            for (const auto& beat : retimed) {
                                bytes.append(char(beat.beatInBar));
                                bytes.append(flags);
                            }
                            put32(bytes, 8, bytes.size());
                        } else {
                            shiftTime(bytes, 28, gridDeltaMs, track.durationSec);
                            shiftTime(bytes, 36, gridDeltaMs, track.durationSec);
                        }
                    }
                }
                after += bytes; // every other tag remains byte-for-byte unchanged
            }
            // DAT carries basic cues; EXT carries extended cues. Never create a
            // missing sidecar (which would imply inventing analysis or waveform data).
            const bool dat = path.endsWith(".DAT", Qt::CaseInsensitive);
            const bool ext = path.endsWith(".EXT", Qt::CaseInsensitive);
            require(pathVerified || (!dat && !ext && !containsCueTags),
                    "Analysis file has no verifiable audio path; USB writing refused");
            if (cuesChanged && (dat || ext || containsCueTags))
                for (int listType : {0, 1}) {
                    const auto type = ext ? QByteArray("PCO2") : QByteArray("PCOB");
                    const auto key = QString::fromLatin1(type) + QString::number(listType);
                    if (!cueTags.contains(key)) after += cueSection({}, ext, listType, cues, track.durationSec);
                }
            put32(after, 8, after.size());
            require(after.size() <= maxBytes, "Edited analysis file is too large");
            (void)sections(after);
            finalHashes.insert(path, hash(after));
            if (after != before) files.append({path, before, after});
        }
        require((!gridDeltaMs && !bpmChanged) || sawPrimaryGrid, "No supported static grid is available");
        QHash<QString, QByteArray> libraryOverrides;
        if (bpmChanged) {
            auto prepared = LibraryBpmWriter{}.prepare(root, track, bpm100);
            if (!prepared.ok) throw std::runtime_error(prepared.error.toStdString());
            for (auto& file : prepared.files) {
                libraryOverrides.insert(file.path, file.after);
                finalHashes.insert(file.path, hash(file.after));
                files.append(std::move(file));
            }
        }
        const auto expectedIndexRevision = libraryOverrides.isEmpty()
            ? indexRevision : libraryRevision(root, libraryOverrides);
        if (files.isEmpty()) { result.ok = true; result.revision = expectedRevision; return result; }
        require(stillAuthorized() && revision(root, track) == expectedRevision, "USB changed before saving");
        for (const auto& file : files)
            require(QFileInfo(file.path).isWritable() && QFileInfo(QFileInfo(file.path).absolutePath()).isWritable(),
                    "A USB metadata file or its directory is read-only");
        require(QDir().mkpath(dir), "Cannot prepare USB edit backups");
        journalCreated = true;
        syncDirectory(QDir(root).filePath("PIONEER"));
        QJsonArray records;
        for (int i = 0; i < files.size(); ++i) {
            saveFile(QDir(dir).filePath(QString::number(i) + ".bak"), files[i].before);
            records.append(QJsonObject{
                {"path", QDir(root).relativeFilePath(files[i].path)},
                {"old", QString::fromLatin1(hash(files[i].before))},
                {"new", QString::fromLatin1(hash(files[i].after))}});
        }
        saveFile(QDir(dir).filePath("manifest.json"), QJsonDocument(QJsonObject{
            {"version", 1}, {"files", records}}).toJson(QJsonDocument::Compact));
        for (const auto& file : files) {
            require(stillAuthorized(), "USB editing was disabled before completion");
            require(QFileInfo(file.path).canonicalFilePath() == file.path
                    && hash(readFile(file.path)) == hash(file.before), "USB changed while saving");
            saveFile(file.path, file.after);
            require(hash(readFile(file.path)) == hash(file.after), "USB metadata verification failed");
        }
        require(stillAuthorized() && sidecars(root, track) == sourcePaths
                    && libraryRevision(root) == expectedIndexRevision,
                "USB library or sidecars changed while saving");
        for (auto expected = finalHashes.cbegin(); expected != finalHashes.cend(); ++expected)
            require(hash(readFile(expected.key())) == expected.value(), "USB analysis changed during verification");
        saveFile(QDir(dir).filePath("committed"), QByteArray("1"));
        result.revision = revision(root, track);
        require(!result.revision.isEmpty(), "Cannot verify updated USB metadata");
        retireJournal(dir);
        result.ok = true;
    } catch (const std::exception& error) {
        result.error = QString::fromUtf8(error.what());
        // The durable journal intentionally remains if rollback cannot complete.
        // Recovery verifies all identities/hashes before touching originals.
        if (journalCreated && QFileInfo::exists(QDir(dir).filePath("manifest.json"))) {
            const auto restored = recover(root, [&] { return !identity.isEmpty() && rootIdentity(root) == identity; });
            if (!restored.ok) result.error += QStringLiteral("; ") + restored.error;
        } else if (journalCreated) {
            QDir(dir).removeRecursively(); // no original was published before the manifest
        }
    }
    return result;
}
} // namespace rekordbox
