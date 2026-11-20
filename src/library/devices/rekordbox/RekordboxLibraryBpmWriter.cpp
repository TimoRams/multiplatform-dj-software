#include "library/devices/rekordbox/RekordboxLibraryBpmWriter.h"
#include "library/devices/rekordbox/RekordboxDeviceSource.h"
#include "library/devices/rekordbox/RekordboxSqlCipher.h"
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtEndian>
#include <memory>
#include <stdexcept>
#include <limits>

namespace rekordbox {
namespace {
void require(bool ok, const char* error) { if (!ok) throw std::runtime_error(error); }
QByteArray read(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly) && file.size() <= 128 * 1024 * 1024,
            "Cannot stage USB index; BPM editing supports indexes up to 128 MB");
    auto bytes = file.readAll();
    require(bytes.size() == file.size() && file.error() == QFileDevice::NoError, "Cannot read complete USB index");
    return bytes;
}
bool sameTrack(const QString& root, const Track& candidate, const Track& target)
{
    return DeviceSource::resolveContainedPath(root, candidate.relativeAudioPath) == target.audioPath
        && DeviceSource::resolveContainedPath(root, candidate.relativeAnalysisPath) == target.analysisPath;
}
#ifdef BROCKDJ_HAVE_SQLCIPHER
QByteArray updateModernCopy(const QString& root, const QString& path, const Track& target, int bpm100,
                            bool& matched)
{
    const auto* api = detail::sqlCipherApi();
    require(api != nullptr, "SQLCipher is required to update a OneLibrary BPM");
    QTemporaryDir temporary;
    require(temporary.isValid(), "Cannot create a private BPM staging directory");
    const auto copy = temporary.filePath("exportLibrary.db");
    require(QFile::copy(path, copy), "Cannot copy OneLibrary to private staging");
    QFile::setPermissions(copy, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    sqlite3* raw = nullptr;
    const auto opened = api->sqlite3_open_v2(copy.toUtf8().constData(), &raw,
                                            SQLITE_OPEN_READWRITE | SQLITE_OPEN_NOMUTEX, nullptr);
    std::unique_ptr<sqlite3, decltype(api->sqlite3_close)> db(raw, api->sqlite3_close);
    require(opened == SQLITE_OK && db, "Cannot open staged OneLibrary database");
    const auto execute = [&](const QByteArray& sql) {
        require(api->sqlite3_exec(db.get(), sql.constData(), nullptr, nullptr, nullptr) == SQLITE_OK,
                "Cannot update staged OneLibrary BPM");
    };
    execute(detail::cipherKeyPragma);
    execute("PRAGMA temp_store=MEMORY; PRAGMA foreign_keys=ON;");
    using Statement = std::unique_ptr<sqlite3_stmt, decltype(api->sqlite3_finalize)>;
    const auto prepare = [&](const char* sql) {
        sqlite3_stmt* statement = nullptr;
        const auto status = api->sqlite3_prepare_v2(db.get(), sql, -1, &statement, nullptr);
        Statement result(statement, api->sqlite3_finalize);
        require(status == SQLITE_OK && result, "Unsupported staged OneLibrary schema");
        return result;
    };
    const auto text = [&](sqlite3_stmt* statement, int column) {
        const auto* value = api->sqlite3_column_text(statement, column);
        return value ? QString::fromUtf8(reinterpret_cast<const char*>(value),
                                          api->sqlite3_column_bytes(statement, column)) : QString{};
    };
    const auto integrity = [&] {
        auto statement = prepare("PRAGMA integrity_check");
        require(api->sqlite3_step(statement.get()) == SQLITE_ROW && text(statement.get(), 0) == "ok"
                    && api->sqlite3_step(statement.get()) == SQLITE_DONE,
                "Staged OneLibrary integrity check failed");
    };
    integrity();
    {
        auto statement = prepare("SELECT COUNT(*) FROM sqlite_master WHERE type='trigger'");
        require(api->sqlite3_step(statement.get()) == SQLITE_ROW
                    && api->sqlite3_column_int64(statement.get(), 0) == 0,
                "BPM editing refuses a OneLibrary database with triggers");
    }
    {
        auto statement = prepare("PRAGMA table_xinfo(content)");
        int status = SQLITE_OK;
        while ((status = api->sqlite3_step(statement.get())) == SQLITE_ROW)
            require(api->sqlite3_column_int(statement.get(), 6) == 0,
                    "BPM editing refuses generated OneLibrary content columns");
        require(status == SQLITE_DONE, "Cannot validate staged OneLibrary columns");
    }
    QStringList ids;
    {
        auto statement = prepare("SELECT content_id,path,analysisDataFilePath FROM content");
        int status = SQLITE_OK, rows = 0;
        while ((status = api->sqlite3_step(statement.get())) == SQLITE_ROW) {
            require(++rows <= 1'000'000, "OneLibrary is too large to validate safely");
            Track row;
            row.relativeAudioPath = text(statement.get(), 1);
            row.relativeAnalysisPath = text(statement.get(), 2);
            if (!sameTrack(root, row, target)) continue;
            const auto id = api->sqlite3_column_int64(statement.get(), 0);
            require(id > 0 && id <= std::numeric_limits<quint32>::max()
                        && api->sqlite3_column_type(statement.get(), 0) == SQLITE_INTEGER,
                    "Invalid OneLibrary BPM row identifier");
            ids.append(QString::number(id));
        }
        require(status == SQLITE_DONE, "Cannot enumerate staged OneLibrary content");
    }
    if (ids.isEmpty()) return {};
    matched = true;
    execute("BEGIN IMMEDIATE");
    execute(QStringLiteral("UPDATE content SET bpmx100=%1 WHERE content_id IN (%2)")
                .arg(bpm100).arg(ids.join(',')).toUtf8());
    execute("COMMIT");
    {
        auto checkpoint = prepare("PRAGMA wal_checkpoint(TRUNCATE)");
        require(api->sqlite3_step(checkpoint.get()) == SQLITE_ROW
                    && api->sqlite3_column_int(checkpoint.get(), 0) == 0,
                "Cannot finalize staged OneLibrary WAL");
    }
    integrity();
    db.reset();
    require(QFileInfo(copy + "-wal").size() <= 0 && QFileInfo(copy + "-journal").size() <= 0,
            "Staged OneLibrary has uncheckpointed data");
    return read(copy);
}
#endif
} // namespace

LibraryBpmWriter::Result LibraryBpmWriter::prepare(const QString& root, const Track& target, int bpm100) const
{
    Result result;
    try {
        require(bpm100 >= 2000 && bpm100 <= 30000, "Unsupported USB BPM");
        bool matched = false;
        for (const auto& name : {QStringLiteral("export.pdb"), QStringLiteral("exportExt.pdb")}) {
            const auto relative = "PIONEER/rekordbox/" + name;
            if (!QFileInfo::exists(QDir(root).filePath(relative))) continue;
            const auto path = DeviceSource::resolveContainedPath(root, relative);
            require(!path.isEmpty() && path == QFileInfo(QDir(root).filePath(relative)).absoluteFilePath(),
                    "Aliased or out-of-device legacy BPM index is not writable");
            const auto parsed = PdbReader{}.readReadOnly(path);
            require(parsed.ok, "Unsupported legacy BPM index");
            auto before = read(path), after = before;
            for (const auto& row : parsed.tracks) {
                if (!sameTrack(root, row, target)) continue;
                const auto offset = row.legacyBpmOffset;
                require(offset >= 56 && offset + 20 <= quint64(after.size())
                        && qFromLittleEndian<quint32>(after.constData() + offset + 16) == row.id
                        && qFromLittleEndian<quint32>(after.constData() + offset) == quint32(qRound(row.bpm * 100)),
                        "Legacy BPM row no longer matches its index");
                qToLittleEndian<quint32>(quint32(bpm100), after.data() + offset);
                matched = true;
            }
            if (after != before) result.files.append({path, before, after});
        }
        const auto modernRelative = QStringLiteral("PIONEER/rekordbox/exportLibrary.db");
        if (QFileInfo::exists(QDir(root).filePath(modernRelative))) {
            const auto path = DeviceSource::resolveContainedPath(root, modernRelative);
            require(!path.isEmpty() && path == QFileInfo(QDir(root).filePath(modernRelative)).absoluteFilePath(),
                    "Aliased or out-of-device OneLibrary index is not writable");
#ifdef BROCKDJ_HAVE_SQLCIPHER
            const auto before = read(path);
            auto after = updateModernCopy(root, path, target, bpm100, matched);
            if (!after.isEmpty() && after != before) result.files.append({path, before, std::move(after)});
#else
            require(false, "SQLCipher is required to update a OneLibrary BPM");
#endif
        }
        require(matched, "No matching library BPM record; USB files were not changed");
        result.ok = true;
    } catch (const std::exception& error) {
        result.files.clear();
        result.error = QString::fromUtf8(error.what());
    }
    return result;
}
} // namespace rekordbox
