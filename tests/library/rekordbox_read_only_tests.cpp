#include "library/devices/DeviceLibraryManager.h"
#include "library/devices/rekordbox/RekordboxDeviceSource.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QThread>

#include <taglib/mpegfile.h>
#include <taglib/tag.h>

#include <algorithm>
#include <cstring>
#include <iostream>
#include <string>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#ifdef BROCKDJ_HAVE_SQLCIPHER
#include <sqlite3.h>
#endif

#ifdef Q_OS_LINUX
#include <sys/resource.h>
#endif

namespace {

bool require(bool value, const char* message)
{
    if (!value)
        std::cerr << "FAIL: " << message << '\n';
    return value;
}

bool createFileSymlink(const QString& targetPath, const QString& linkPath)
{
#ifdef Q_OS_WIN
    const std::wstring target = QDir::toNativeSeparators(targetPath).toStdWString();
    const std::wstring link = QDir::toNativeSeparators(linkPath).toStdWString();
    if (::CreateSymbolicLinkW(link.c_str(), target.c_str(),
                              SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != 0)
        return true;
    std::cerr << "CreateSymbolicLinkW failed with Windows error "
              << ::GetLastError() << '\n';
    return false;
#else
    return QFile::link(targetPath, linkPath);
#endif
}

void putLe16(QByteArray& bytes, qsizetype offset, quint16 value)
{
    bytes[offset] = static_cast<char>(value & 0xffU);
    bytes[offset + 1] = static_cast<char>((value >> 8) & 0xffU);
}

void putLe24(QByteArray& bytes, qsizetype offset, quint32 value)
{
    bytes[offset] = static_cast<char>(value & 0xffU);
    bytes[offset + 1] = static_cast<char>((value >> 8) & 0xffU);
    bytes[offset + 2] = static_cast<char>((value >> 16) & 0xffU);
}

void putLe32(QByteArray& bytes, qsizetype offset, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        bytes[offset + i] = static_cast<char>((value >> (i * 8)) & 0xffU);
}

void putBe16(QByteArray& bytes, qsizetype offset, quint16 value)
{
    bytes[offset] = static_cast<char>((value >> 8) & 0xffU);
    bytes[offset + 1] = static_cast<char>(value & 0xffU);
}

void putBe32(QByteArray& bytes, qsizetype offset, quint32 value)
{
    for (int i = 0; i < 4; ++i)
        bytes[offset + i] = static_cast<char>((value >> ((3 - i) * 8)) & 0xffU);
}

QByteArray deviceSqlString(const QString& text)
{
    const QByteArray latin = text.toLatin1();
    const bool latin1 = QString::fromLatin1(latin) == text;
    QByteArray encoded;
    if (latin1 && latin.size() <= 126) {
        encoded.reserve(latin.size() + 1);
        encoded.append(static_cast<char>(((latin.size() + 1) << 1) | 1));
        encoded.append(latin);
        return encoded;
    }
    if (latin1) {
        encoded.resize(4);
        encoded[0] = 0x40;
        putLe16(encoded, 1, static_cast<quint16>(latin.size() + 4));
        encoded.append(latin);
        return encoded;
    }

    QByteArray utf16;
    utf16.reserve(text.size() * 2);
    for (const QChar unit : text) {
        utf16.append(static_cast<char>(unit.unicode() & 0xffU));
        utf16.append(static_cast<char>((unit.unicode() >> 8) & 0xffU));
    }
    encoded.resize(4);
    encoded[0] = static_cast<char>(0x90);
    putLe16(encoded, 1, static_cast<quint16>(utf16.size() + 4));
    encoded.append(utf16);
    return encoded;
}

QByteArray nameRow(quint32 type, quint32 id, const QString& name)
{
    QByteArray row;
    if (type == 1 || type == 13) {
        row.resize(4);
        putLe32(row, 0, id);
        row.append(deviceSqlString(name));
    } else if (type == 5) {
        row.resize(8);
        putLe32(row, 0, id);
        putLe32(row, 4, id);
        row.append(deviceSqlString(name));
    } else if (type == 2) {
        row.resize(12);
        putLe32(row, 4, id);
        row[9] = 12;
        row.append(deviceSqlString(name));
    } else if (type == 3) {
        row.resize(24);
        putLe32(row, 12, id);
        row[21] = 24;
        row.append(deviceSqlString(name));
    }
    return row;
}

QByteArray colorRow(quint16 id, const QString& name)
{
    QByteArray row(8, '\0');
    putLe16(row, 5, id);
    row.append(deviceSqlString(name));
    return row;
}

QByteArray trackRow(quint32 id, const QString& title, const QString& audioPath,
                    const QString& analysisPath,
                    const QString& comment = QStringLiteral("Golden comment"))
{
    QByteArray row(136, '\0');
    putLe32(row, 28, 60);       // artwork
    putLe32(row, 32, 40);       // key
    putLe32(row, 48, 320);      // bitrate
    putLe32(row, 56, 12'800);   // BPM * 100
    putLe32(row, 60, 10);       // genre
    putLe32(row, 64, 30);       // album
    putLe32(row, 68, 20);       // artist
    putLe32(row, 72, id);
    putLe16(row, 84, 240);
    row[88] = 5;                // color
    row[89] = 4;                // rating

    const auto add = [&row](int slot, const QString& value) {
        const auto offset = static_cast<quint16>(row.size());
        putLe16(row, 94 + slot * 2, offset);
        row.append(deviceSqlString(value));
    };
    add(14, analysisPath);
    add(16, comment);
    add(17, title);
    add(20, audioPath);
    return row;
}

QByteArray playlistRow(quint32 parent, quint32 order, quint32 id, bool folder,
                       const QString& name)
{
    QByteArray row(20, '\0');
    putLe32(row, 0, parent);
    putLe32(row, 8, order);
    putLe32(row, 12, id);
    putLe32(row, 16, folder ? 1U : 0U);
    row.append(deviceSqlString(name));
    return row;
}

QByteArray playlistEntryRow(quint32 order, quint32 trackId, quint32 playlistId)
{
    QByteArray row(12, '\0');
    putLe32(row, 0, order);
    putLe32(row, 4, trackId);
    putLe32(row, 8, playlistId);
    return row;
}

struct TableFixture {
    quint32 type = 0;
    QVector<QByteArray> rows;
};

QByteArray pdbFixture(const QVector<TableFixture>& tables)
{
    constexpr qsizetype pageSize = 4096;
    struct PageFixture {
        quint32 type = 0;
        QVector<QByteArray> rows;
        quint32 page = 0;
        quint32 next = 0;
    };
    struct TablePages {
        quint32 type = 0;
        quint32 first = 0;
        quint32 last = 0;
    };

    QVector<PageFixture> pages;
    QVector<TablePages> tablePages;
    quint32 nextPage = 1;
    for (const auto& table : tables) {
        TablePages refs{table.type, nextPage, nextPage};
        for (qsizetype firstRow = 0; firstRow < table.rows.size(); firstRow += 16) {
            PageFixture page;
            page.type = table.type;
            page.page = nextPage++;
            const qsizetype end = std::min(firstRow + 16, table.rows.size());
            for (qsizetype row = firstRow; row < end; ++row)
                page.rows.append(table.rows.at(row));
            pages.append(page);
        }
        refs.last = nextPage - 1;
        for (qsizetype i = refs.first - 1; i + 1 < refs.last; ++i)
            pages[i].next = pages[i].page + 1;
        if (refs.last > 0)
            pages[refs.last - 1].next = refs.last;
        tablePages.append(refs);
    }

    QByteArray pdb(static_cast<qsizetype>(nextPage) * pageSize, '\0');
    putLe32(pdb, 4, pageSize);
    putLe32(pdb, 8, static_cast<quint32>(tablePages.size()));
    for (qsizetype i = 0; i < tablePages.size(); ++i) {
        const qsizetype base = 28 + i * 16;
        putLe32(pdb, base, tablePages[i].type);
        putLe32(pdb, base + 8, tablePages[i].first);
        putLe32(pdb, base + 12, tablePages[i].last);
    }

    for (const auto& page : pages) {
        const qsizetype start = static_cast<qsizetype>(page.page) * pageSize;
        const qsizetype end = start + pageSize;
        putLe32(pdb, start + 4, page.page);
        putLe32(pdb, start + 8, page.type);
        putLe32(pdb, start + 12, page.next);
        putLe24(pdb, start + 24, static_cast<quint32>(page.rows.size()));
        quint16 present = 0;
        qsizetype cursor = 0;
        for (qsizetype i = 0; i < page.rows.size(); ++i) {
            const QByteArray& row = page.rows.at(i);
            std::memcpy(pdb.data() + start + 40 + cursor, row.constData(), row.size());
            const qsizetype group = i / 16;
            const qsizetype item = i % 16;
            const qsizetype indexBase = end - group * 0x24;
            putLe16(pdb, indexBase - (6 + item * 2), static_cast<quint16>(cursor));
            present |= static_cast<quint16>(1U << item);
            putLe16(pdb, indexBase - 4, present);
            cursor += row.size();
        }
    }
    return pdb;
}

QByteArray section(const char tag[5], const QByteArray& body)
{
    QByteArray value(12, '\0');
    std::memcpy(value.data(), tag, 4);
    putBe32(value, 4, 12);
    putBe32(value, 8, static_cast<quint32>(12 + body.size()));
    value.append(body);
    return value;
}

QByteArray cueEntry(quint32 hotCue, quint8 type, quint32 timeMs, quint32 loopMs)
{
    QByteArray value(56, '\0');
    std::memcpy(value.data(), "PCPT", 4);
    putBe32(value, 4, 16);
    putBe32(value, 8, value.size());
    putBe32(value, 12, hotCue);
    value[28] = static_cast<char>(type);
    putBe32(value, 32, timeMs);
    putBe32(value, 36, loopMs);
    return value;
}

QByteArray legacyCueSection(quint32 listType, const QVector<QByteArray>& cues)
{
    QByteArray body(12, '\0');
    putBe32(body, 0, listType);
    putBe16(body, 6, static_cast<quint16>(cues.size()));
    for (const auto& cue : cues)
        body.append(cue);
    return section("PCOB", body);
}

QByteArray extendedCueSection()
{
    QByteArray body(8, '\0');
    putBe32(body, 0, 1);
    putBe16(body, 4, 1);
    const QString label = QStringLiteral("Drop");
    QByteArray comment;
    for (const QChar unit : label + QChar('\0')) {
        comment.append(static_cast<char>((unit.unicode() >> 8) & 0xffU));
        comment.append(static_cast<char>(unit.unicode() & 0xffU));
    }
    QByteArray cue(48 + comment.size(), '\0');
    std::memcpy(cue.data(), "PCP2", 4);
    putBe32(cue, 4, 44);
    putBe32(cue, 8, cue.size());
    putBe32(cue, 12, 1);
    cue[16] = 1;
    putBe32(cue, 20, 30'250);
    putBe32(cue, 24, 0xffffffffU);
    putBe32(cue, 40, comment.size());
    std::memcpy(cue.data() + 44, comment.constData(), comment.size());
    const qsizetype color = 44 + comment.size();
    cue[color] = 1;
    cue[color + 1] = static_cast<char>(0x12);
    cue[color + 2] = static_cast<char>(0x34);
    cue[color + 3] = static_cast<char>(0x56);
    body.append(cue);
    return section("PCO2", body);
}

QByteArray analysisFile(const QVector<QByteArray>& sections)
{
    QByteArray value(12, '\0');
    std::memcpy(value.data(), "PMAI", 4);
    putBe32(value, 4, 12);
    for (const auto& item : sections)
        value.append(item);
    putBe32(value, 8, value.size());
    return value;
}

QByteArray datFixture()
{
    QByteArray beatBody(12 + 4 * 8, '\0');
    putBe32(beatBody, 8, 4);
    const quint32 times[] {500, 1000, 1625, 2250};
    for (int i = 0; i < 4; ++i) {
        const qsizetype offset = 12 + i * 8;
        putBe16(beatBody, offset, static_cast<quint16>(i + 1));
        putBe16(beatBody, offset + 2, i == 0 ? 12'000 : 9'600);
        putBe32(beatBody, offset + 4, times[i]);
    }
    return analysisFile({
        section("PQTZ", beatBody),
        legacyCueSection(0, {cueEntry(0, 1, 64'000, 0xffffffffU),
                             cueEntry(0, 2, 90'000, 94'000)}),
        legacyCueSection(1, {cueEntry(1, 1, 30'250, 0xffffffffU)}),
        section("ZZZZ", {})
    });
}

QByteArray maskedPhraseSection(quint16 endBeat = 4)
{
    QByteArray tag = section("PSSI", QByteArray(20 + 2 * 24, '\0'));
    putBe32(tag, 4, 32);
    putBe16(tag, 12, 1);
    putBe16(tag, 14, 24);
    putBe16(tag, 16, 2);
    putBe16(tag, 18, 1); // High mood
    putBe16(tag, 26, endBeat);
    putBe16(tag, 32, 1);
    putBe16(tag, 34, 2); // Intro 2 starts off the downbeat
    putBe16(tag, 36, 1);
    putBe16(tag, 56, 2);
    putBe16(tag, 58, 3);
    putBe16(tag, 60, 2);
    tag[65] = 1; // Up 3
    const auto mask = QByteArray::fromHex("cde3f0fce7f0aff0ebd4ebede3ebf5eaebf6e3");
    for (qsizetype i = 18; i < tag.size(); ++i)
        tag[i] = static_cast<char>(tag[i] ^ mask.at((i - 18) % mask.size()));
    return tag;
}

bool saveFile(const QString& path, const QByteArray& data)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    const bool complete = file.write(data) == data.size();
    file.close();
    return complete;
}

void setTreeOwnerWritable(const QString& root)
{
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    QStringList paths;
    while (it.hasNext())
        paths.prepend(it.next());
    for (const QString& path : paths) {
        const QFileInfo info(path);
        QFile::setPermissions(path, info.isDir()
            ? QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
            : QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    }
    QFile::setPermissions(root, QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                    | QFileDevice::ExeOwner);
}

#ifdef BROCKDJ_HAVE_SQLCIPHER
// Builds an encrypted device database the way the exporting software writes
// one, so the identity reader can be tested without shipping a real device
// export. This writes into the test's own temporary directory only.
bool writeIdentityFixture(const QString& path, const QString& deviceName, int colorType)
{
    static const char* const keyPragma =
        "PRAGMA key = 'r8gddnr4k847830ar6cqzbkk0el6qytmb3trbbx805jm74vez64i5o8fnrqryqls';";
    sqlite3* db = nullptr;
    if (sqlite3_open_v2(path.toUtf8().constData(), &db,
                        SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr) != SQLITE_OK) {
        sqlite3_close(db);
        return false;
    }
    const QString script =
        QStringLiteral("CREATE TABLE property(deviceName varchar, dbVersion varchar,"
                       " numberOfContents integer, createdDate varchar,"
                       " backGroundColorType integer, myTagMasterDBID integer);"
                       "INSERT INTO property VALUES('%1', '1000', 3, '2026-01-01', %2, 1);")
            .arg(QString(deviceName).replace(QLatin1Char('\''), QLatin1String("''")))
            .arg(colorType);
    const bool wrote =
        sqlite3_exec(db, keyPragma, nullptr, nullptr, nullptr) == SQLITE_OK
        && sqlite3_exec(db, script.toUtf8().constData(), nullptr, nullptr, nullptr) == SQLITE_OK;
    sqlite3_close(db);
    return wrote;
}
#endif

bool sourceReadOnlyAudit()
{
    const QString root = QStringLiteral(SOURCE_DIR "/src/library/devices/rekordbox");
    const QStringList forbidden {
        QStringLiteral("QIODevice::WriteOnly"), QStringLiteral("QIODevice::ReadWrite"),
        QStringLiteral("QSaveFile"), QStringLiteral("QFile::remove"),
        QStringLiteral("QFile::rename"), QStringLiteral("QFile::resize"),
        QStringLiteral(".mkdir("), QStringLiteral(".mkpath("),
        // The device database must never be opened in a mode that lets SQLite
        // write, create or journal anything on the connected medium.
        QStringLiteral("SQLITE_OPEN_READWRITE"), QStringLiteral("SQLITE_OPEN_CREATE"),
        QStringLiteral("sqlite3_open("), QStringLiteral("sqlite3_exec(db, \"INSERT"),
        QStringLiteral("journal_mode")
    };
    int explicitReadOnlyOpens = 0;
    QDirIterator it(root, {QStringLiteral("*.cpp"), QStringLiteral("*.h")},
                    QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const auto path = it.next();
        // The opt-in metadata writer is audited by mutation/recovery tests.
        // Every reader and database accessor retains the strict read-only audit.
        if (QFileInfo(path).fileName().startsWith("RekordboxAnalysisWriter.")
            || QFileInfo(path).fileName().startsWith("RekordboxLibraryBpmWriter.")) continue;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return false;
        const QString text = QString::fromUtf8(file.readAll());
        explicitReadOnlyOpens += text.count(QStringLiteral("file.open(QIODevice::ReadOnly)"));
        QString readers = text;
        if (QFileInfo(path).fileName() == QLatin1String("RekordboxDeviceSource.cpp")) {
            const auto repair = text.indexOf(QLatin1String("ReadResult DeviceSource::restoreAudioFilename("));
            const auto end = text.indexOf(QLatin1String("AnalysisReader::Result DeviceSource::readAnalysisReadOnly("), repair);
            if (repair < 0 || end <= repair)
                return false;
            readers.remove(repair, end - repair);
        }
        for (const QString& token : forbidden) {
            // Explicit opt-in audio repair can create missing folders. The
            // remaining restrictions also apply to the repair entry point.
            const auto& audited = token == QLatin1String(".mkdir(") ? readers : text;
            if (audited.contains(token)) {
                std::cerr << "Forbidden Rekordbox source token: "
                          << token.toStdString() << '\n';
                return false;
            }
        }
    }
    return explicitReadOnlyOpens >= 2;
}

} // namespace

bool createTaggedFatMp3(const QString& path)
{
    const auto source = QStringLiteral(SOURCE_DIR "/libs/JUCE/examples/Assets/Notifications/sounds/solemn.mp3");
    if (!QFile::copy(source, path))
        return false;
#ifdef Q_OS_WIN
    const auto nativePath = path.toStdWString();
#else
    const auto nativePath = path.toStdString();
#endif
    TagLib::MPEG::File mp3(nativePath.c_str());
    if (!mp3.isValid() || !mp3.tag())
        return false;
    mp3.tag()->setTitle("Test Track");
    mp3.tag()->setArtist("Test Artist");
    return mp3.save();
}

bool runRekordboxModernTests();
bool runRekordboxPreviewTests();
bool runRekordboxWriteTests(const QByteArray& indexFixture);

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    bool ok = true;
    QTemporaryDir temp;
    ok &= require(temp.isValid(), "temporary fixture root");
    {
        QTemporaryDir fat;
        const auto alias = fat.filePath(QStringLiteral("Contents/TEST~1.MP0"));
        const auto db = fat.filePath(QStringLiteral("PIONEER/rekordbox/export.pdb"));
        QDir().mkpath(QFileInfo(alias).path());
        QDir().mkpath(QFileInfo(db).path());
        ok &= require(createTaggedFatMp3(alias), "write tagged MP3 with a FAT short name");
        auto row = trackRow(79, QStringLiteral("Test Track"), QStringLiteral("/Contents/Test Track.mp3"),
                            QStringLiteral("/PIONEER/USBANLZ/ANLZ0000.DAT"));
        putLe32(row, 16, static_cast<quint32>(QFileInfo(alias).size()));
        ok &= require(saveFile(db, pdbFixture({{0, {row}}, {2, {nameRow(2, 20, QStringLiteral("Test Artist"))}}})),
                      "write legacy export with audio size");
        auto index = rekordbox::DeviceSource{}.readIndexReadOnly(fat.path(), QStringLiteral("fat"));
        ok &= require(index.ok && index.index.tracks.size() == 1
                          && index.index.tracks.front().audioPath == QFileInfo(alias).canonicalFilePath()
                          && index.index.tracks.front().audioPathRecovered,
                      "legacy tracks resolve to a verified FAT short-name MP3");
        if (index.ok && !index.index.tracks.isEmpty()) {
            auto track = index.index.tracks.front();
            const auto duplicate = fat.filePath(QStringLiteral("Contents/TEST~2.MP0"));
            ok &= require(QFile::copy(alias, duplicate), "create two matching short names");
            rekordbox::DeviceSource::resolveTrackMedia(fat.path(), track);
            ok &= require(track.audioPath.isEmpty() && track.audioPathError.contains(QStringLiteral("Several FAT")),
                          "revalidation rejects ambiguous FAT short names");
            const auto restore = [&](bool allowed) {
                return rekordbox::DeviceSource{}.restoreAudioFilename(
                    fat.path(), QStringLiteral("fat"), track.sourceAwareId, [allowed] { return allowed; });
            };
            const auto original = fat.filePath(QStringLiteral("Contents/Test Track.mp3"));
            ok &= require(!restore(true).ok && !QFile::exists(original),
                          "repair must leave the destination absent when candidates are ambiguous");
            ok &= require(QFile::remove(duplicate), "remove the duplicate");
            ++track.exportedAudioSize;
            rekordbox::DeviceSource::resolveTrackMedia(fat.path(), track);
            ok &= require(track.audioPath.isEmpty(), "reject a different audio size");
            --track.exportedAudioSize;
            track.artist = QStringLiteral("Other Artist");
            rekordbox::DeviceSource::resolveTrackMedia(fat.path(), track);
            ok &= require(track.audioPath.isEmpty(), "reject different embedded metadata");
            track.artist = QStringLiteral("Test Artist");
            ok &= require(!restore(false).ok && !QFile::exists(original),
                          "repair must honor disabled write access");
            ok &= require(restore(true).ok && QFileInfo(original).size() == QFileInfo(alias).size()
                              && QFile::exists(alias),
                          "repair must restore the exact exported path and preserve the alias");
            ok &= require(!restore(true).ok && QFile::exists(original),
                          "repair must never overwrite an existing file");
            rekordbox::DeviceSource::resolveTrackMedia(fat.path(), track);
            ok &= require(track.audioPath == QFileInfo(original).canonicalFilePath() && !track.audioPathRecovered,
                          "exact export paths take priority over FAT aliases");
            ok &= require(QFile::remove(original) && QFile::remove(alias)
                              && saveFile(alias, QByteArray(track.exportedAudioSize, '\0')),
                          "write invalid audio with the expected size");
            rekordbox::DeviceSource::resolveTrackMedia(fat.path(), track);
            ok &= require(track.audioPath.isEmpty(), "reject corrupt MP3 data");
            const QString replacement = fat.filePath(QStringLiteral("Original fixture outside Contents.mp3"));
            ok &= require(createTaggedFatMp3(replacement), "write a standalone original MP3 fixture");
            const auto restoreFrom = [&](const QString& path) {
                return rekordbox::DeviceSource{}.restoreAudioFilename(
                    fat.path(), QStringLiteral("fat"), track.sourceAwareId, [] { return true; }, path);
            };
            ok &= require(!restoreFrom(alias).ok && !QFile::exists(original),
                          "an explicitly selected file must still decode as the expected MP3");
            ok &= require(restoreFrom(replacement).ok && QFile::exists(replacement)
                              && QFileInfo(original).size() == QFileInfo(replacement).size(),
                          "repair can copy the verified original MP3 when the alias is unreadable");
            ok &= require(QFile::remove(original) && restore(true).ok && QFileInfo(original).exists(),
                          "automatic repair must find a renamed MP3 elsewhere on the stick");
            const auto secondRenamed = fat.filePath(QStringLiteral("Second renamed fixture.mp3"));
            ok &= require(QFile::remove(original) && QFile::copy(replacement, secondRenamed)
                              && !restore(true).ok && !QFileInfo(original).exists(),
                          "automatic repair must reject two renamed MP3s that both match");
            ok &= require(rekordbox::DeviceSource::repairAudioRelativePath(fat.path(),
                              QStringLiteral("E:/Export/Contents/Test Track.mp3"))
                              == QStringLiteral("Contents/Test Track.mp3")
                              && rekordbox::DeviceSource::repairAudioRelativePath(fat.path(),
                                  QStringLiteral("/Contents/../Test Track.mp3")).isEmpty(),
                          "repair must resolve an old drive prefix and reject traversal");
        }
    }
    {
        QTemporaryDir wave;
        const auto db = wave.filePath(QStringLiteral("PIONEER/rekordbox/export.pdb"));
        const auto original = wave.filePath(QStringLiteral("Contents/Artist/Album/Untagged track.wav"));
        const auto moved = wave.filePath(QStringLiteral("Backup/Untagged track.wav"));
        const auto renamed = wave.filePath(QStringLiteral("Backup/Renamed audio.wav"));
        QDir().mkpath(QFileInfo(db).path());
        QDir().mkpath(wave.filePath(QStringLiteral("Contents")));
        QDir().mkpath(QFileInfo(moved).path());

        // One second of 16-bit PCM with no ID3 or INFO metadata.
        constexpr quint32 sampleRate = 44100;
        constexpr quint32 dataSize = sampleRate * 2;
        QByteArray pcm = QByteArrayLiteral("RIFF\0\0\0\0WAVEfmt \0\0\0\0");
        pcm.append(QByteArray(44 + dataSize - pcm.size(), '\0'));
        putLe32(pcm, 4, pcm.size() - 8);
        putLe32(pcm, 16, 16);
        putLe16(pcm, 20, 1);
        putLe16(pcm, 22, 1);
        putLe32(pcm, 24, sampleRate);
        putLe32(pcm, 28, dataSize);
        putLe16(pcm, 32, 2);
        putLe16(pcm, 34, 16);
        pcm.replace(36, 4, "data");
        putLe32(pcm, 40, dataSize);

        auto row = trackRow(80, QStringLiteral("Untagged track"), QStringLiteral("/Contents/Artist/Album/Untagged track.wav"),
                            QStringLiteral("/PIONEER/USBANLZ/ANLZ0000.DAT"));
        putLe32(row, 16, pcm.size());
        putLe16(row, 84, 1);
        const auto other = trackRow(81, QStringLiteral("Another track"), QStringLiteral("/Contents/Another track.wav"),
                                    QStringLiteral("/PIONEER/USBANLZ/ANLZ0000.DAT"));
        ok &= require(saveFile(db, pdbFixture({
                          {0, {row, other}},
                          {7, {playlistRow(0, 0, 501, false, QStringLiteral("Repair crate"))}},
                          {8, {playlistEntryRow(1, 80, 501), playlistEntryRow(2, 81, 501)}}}))
                          && saveFile(moved, pcm)
                          && saveFile(wave.filePath(QStringLiteral("Contents/Another track.wav")), pcm),
                      "write untagged PCM WAVs and a USB playlist");
        const auto restoreWave = [&](const QString& replacement = {}) {
            return rekordbox::DeviceSource{}.restoreAudioFilename(wave.path(), QStringLiteral("wave"),
                QStringLiteral("rekordbox:wave:80"), [] { return true; }, replacement);
        };
        ok &= require(!QFileInfo(QFileInfo(original).path()).exists()
                          && restoreWave().ok && QFileInfo(original).size() == pcm.size() && QFile::exists(moved),
                      "restoring a verified audio file recreates missing artist and album folders");
        {
            ok &= require(QFile::remove(original), "reset the repaired file for the USB view regression");
            DeviceLibraryManager manager(false, nullptr);
            manager.setUsbLibraryAccess(true, true);
            manager.inspectTestMounts({wave.path()});
            const auto waitFor = [](auto finished) {
                QElapsedTimer timeout;
                timeout.start();
                while (!finished() && timeout.elapsed() < 5000) {
                    QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
                    QThread::msleep(5);
                }
                return finished();
            };
            ok &= require(waitFor([&] { return !manager.busy(); }), "index the USB repair fixture");
            manager.chooseDevice(manager.devices().value(0).toMap().value("id").toString());
            manager.choosePlaylist(QStringLiteral("501"));
            manager.setSort(QStringLiteral("artist"), false);
            manager.setFilterText(QStringLiteral("untagged"));
            const auto trackId = manager.currentTracks().value(0).toMap().value("trackId").toString();
            ok &= require(!trackId.isEmpty()
                              && !manager.currentTracks().value(0).toMap().value("usbPathRecovery").toString().isEmpty(),
                          "the open filtered USB playlist contains a recovered track");

            bool clearedDuringRefresh = false;
            bool repairSucceeded = false;
            const auto tracksChanged = QObject::connect(&manager, &DeviceLibraryManager::currentTracksChanged,
                [&] { clearedDuringRefresh |= manager.currentTracks().isEmpty(); });
            QObject::connect(&manager, &DeviceLibraryManager::audioRestoreFinished,
                [&](const QString& id, bool success, const QString&) { repairSucceeded = id == trackId && success; });
            manager.restoreAudioFilename(trackId, {});
            ok &= require(waitFor([&] { return repairSucceeded && !manager.busy(); })
                              && !clearedDuringRefresh
                              && manager.selectedViewName() == QStringLiteral("Repair crate")
                              && manager.sortField() == QStringLiteral("artist") && !manager.sortAscending()
                              && manager.filterText() == QStringLiteral("untagged")
                              && manager.currentTracks().size() == 1
                              && manager.currentTracks().front().toMap().value("trackId").toString() == trackId
                              && manager.currentTracks().front().toMap().value("filePath").toString()
                                  == QFileInfo(original).canonicalFilePath()
                              && manager.currentTracks().front().toMap().value("usbPathRecovery").toString().isEmpty(),
                          "repair reindexes the open playlist in place and updates the restored row");
            QObject::disconnect(tracksChanged);
            manager.setFilterText({});
            ok &= require(manager.currentTracks().size() == 2,
                          "reloaded playlist still contains its other tracks");
        }
        ok &= require(QFile::remove(original) && QFile::rename(moved, renamed)
                          && !restoreWave().ok && restoreWave(renamed).ok,
                      "renamed untagged WAV must be selected manually");
        ok &= require(QFile::remove(original) && QDir().rmdir(QFileInfo(original).path())
                          && saveFile(moved, QByteArray(pcm.size(), '\0'))
                          && !restoreWave(moved).ok && !QFileInfo(QFileInfo(original).path()).exists(),
                      "corrupt WAV data must not create a missing destination folder");
#ifndef Q_OS_WIN
        const auto album = QFileInfo(original).path();
        const auto outside = temp.filePath(QStringLiteral("usb-repair-outside"));
        ok &= require(QDir().mkpath(outside) && QFile::link(outside, album)
                          && !restoreWave(renamed).ok
                          && !QFile::exists(QDir(outside).filePath(QFileInfo(original).fileName())),
                      "a symlink in the destination hierarchy must never redirect a repair");
#endif
    }
    const QString mount = temp.path() + QStringLiteral("/RB_USB");
    const QString rekordboxDir = mount + QStringLiteral("/PIONEER/rekordbox");
    const QString analysisDir = mount + QStringLiteral("/PIONEER/USBANLZ/000");
    const QString audioDir = mount + QStringLiteral("/Contents/Test");
    QDir().mkpath(rekordboxDir);
    QDir().mkpath(analysisDir);
    QDir().mkpath(audioDir);

    const QVector<TableFixture> tables {
        {0, {trackRow(1001, QStringLiteral("Test Track"),
                      QStringLiteral("/contents/Old Folder/Test.MP3"),
                      QStringLiteral("/PIONEER/USBANLZ/000/ANLZ0000.DAT"),
                      QString(140, QLatin1Char('C'))),
             trackRow(1002, QStringLiteral("Second Ω Track"),
                      QStringLiteral("/Contents/Test/second.mp3"),
                      QStringLiteral("/PIONEER/USBANLZ/000/ANLZ0000.DAT"))}},
        {1, {nameRow(1, 10, QStringLiteral("Techno"))}},
        {2, {nameRow(2, 20, QStringLiteral("Test Artist"))}},
        {3, {nameRow(3, 30, QStringLiteral("Test Album"))}},
        {5, {nameRow(5, 40, QStringLiteral("8A"))}},
        {6, {colorRow(5, QStringLiteral("Blue"))}},
        // Deliberately store child before parent; parser output must follow the
        // explicit Rekordbox tree/order fields, not DeviceSQL heap order.
        {7, {playlistRow(500, 1, 501, false, QStringLiteral("Peak Time")),
             playlistRow(0, 0, 500, true, QStringLiteral("Techno"))}},
        {8, {playlistEntryRow(1, 1001, 501), playlistEntryRow(2, 1002, 501)}},
        {13, {nameRow(13, 60, QStringLiteral("/PIONEER/ART/cover.jpg"))}}
    };
    const QByteArray pdb = pdbFixture(tables);
    const QString pdbPath = rekordboxDir + QStringLiteral("/export.pdb");
    const QString datPath = analysisDir + QStringLiteral("/ANLZ0000.DAT");
    const QString extPath = analysisDir + QStringLiteral("/ANLZ0000.EXT");
    const QString twoExPath = analysisDir + QStringLiteral("/ANLZ0000.2EX");
    ok &= require(saveFile(pdbPath, pdb), "write synthetic PDB fixture");
    ok &= require(saveFile(datPath, datFixture()), "write synthetic DAT fixture");
    const auto ext = analysisFile({extendedCueSection(), maskedPhraseSection()});
    ok &= require(saveFile(extPath, ext),
                  "write synthetic EXT fixture");
    ok &= require(saveFile(twoExPath, analysisFile({section("QQQQ", {})})),
                  "write synthetic 2EX fixture");
    ok &= require(saveFile(audioDir + QStringLiteral("/test.mp3"), QByteArray("audio")),
                  "write first dummy audio file");
    QDir().mkpath(mount + QStringLiteral("/PIONEER/ART"));
    ok &= require(saveFile(mount + QStringLiteral("/PIONEER/ART/cover.jpg"), QByteArray("jpg")),
                  "write dummy artwork file");

    const auto golden = rekordbox::PdbReader{}.readReadOnly(pdbPath);
    ok &= require(golden.ok && golden.tracks.size() == 2, "PDB golden track count");
    ok &= require(golden.tracks.at(0).id == 1001
                      && golden.tracks.at(0).title == QStringLiteral("Test Track")
                      && golden.tracks.at(0).artist == QStringLiteral("Test Artist")
                      && golden.tracks.at(0).album == QStringLiteral("Test Album")
                      && golden.tracks.at(0).genre == QStringLiteral("Techno")
                      && golden.tracks.at(0).key == QStringLiteral("8A")
                      && golden.tracks.at(0).bpm == 128.0
                      && golden.tracks.at(0).durationSec == 240.0
                      && golden.tracks.at(0).rating == 4
                      && golden.tracks.at(0).color == QStringLiteral("Blue")
                      && golden.tracks.at(0).comment.size() == 140
                      && golden.tracks.at(1).title == QStringLiteral("Second Ω Track"),
                  "PDB golden metadata");
    ok &= require(golden.playlists.size() == 2
                      && golden.playlists.at(0).id == 500
                      && golden.playlists.at(1).id == 501
                      && golden.playlists.at(1).trackIds
                             == QVector<quint32>({1001, 1002}),
                  "playlist hierarchy and exact order");

    const auto anlz = rekordbox::AnalysisReader{}.readRelatedReadOnly(datPath);
    ok &= require(anlz.ok && anlz.analysis.beats.size() == 4,
                  "ANLZ beatgrid parsed");
    const QVector<double> expectedBeats{0.5, 1.0, 1.625, 2.25};
    for (qsizetype i = 0; i < expectedBeats.size() && i < anlz.analysis.beats.size(); ++i)
        ok &= require(anlz.analysis.beats.at(i).positionSec == expectedBeats.at(i),
                      "exact beat position");
    ok &= require(anlz.analysis.hotCues.size() == 1
                      && anlz.analysis.hotCues.at(0).positionSec == 30.25
                      && anlz.analysis.hotCues.at(0).label == QStringLiteral("Drop")
                      && anlz.analysis.hotCues.at(0).color == QStringLiteral("#123456"),
                  "hot cue merge");
    ok &= require(anlz.analysis.memoryCues.size() == 1
                      && anlz.analysis.memoryCues.at(0).positionSec == 64.0,
                  "memory cue");
    ok &= require(anlz.analysis.loops.size() == 1
                      && anlz.analysis.loops.at(0).positionSec == 90.0
                      && anlz.analysis.loops.at(0).loopEndSec == 94.0,
                  "loop cue");
    const auto& phrases = anlz.analysis.phrases;
    ok &= require(phrases.size() == 2 && phrases.at(0).label == QStringLiteral("Intro 2")
                      && phrases.at(0).startBeat == 2 && phrases.at(0).endBeat == 3
                      && phrases.at(1).label == QStringLiteral("Up 3")
                      && phrases.at(1).startBeat == 3 && phrases.at(1).endBeat == 4,
                  "masked version-one EXT phrases preserve beat indices and numbered labels");
    const auto damagedPath = temp.filePath(QStringLiteral("bad-phrases.EXT"));
    auto damagedPhrase = maskedPhraseSection();
    putBe16(damagedPhrase, 16, 3);
    ok &= require(saveFile(damagedPath, analysisFile({damagedPhrase, extendedCueSection()})),
                  "create malformed phrase payload with a valid cue section");
    const auto damaged = rekordbox::AnalysisReader{}.readReadOnly(damagedPath);
    ok &= require(damaged.ok && damaged.analysis.phrases.isEmpty()
                      && damaged.analysis.hotCues.size() == 1,
                  "malformed optional PSSI does not discard cues from the same sidecar");

    ok &= require(rekordbox::DeviceSource::resolveContainedPath(
                      mount, QStringLiteral("/Contents/Test/test.mp3"))
                      == QFileInfo(audioDir + QStringLiteral("/test.mp3")).canonicalFilePath(),
                  "mount-relative audio resolution");
    ok &= require(rekordbox::DeviceSource::resolveContainedPath(
                      mount, QStringLiteral("../../etc/passwd")).isEmpty(),
                  "path traversal rejected");
    const QString outsidePath = temp.path() + QStringLiteral("/outside.mp3");
    saveFile(outsidePath, QByteArray("outside"));
    const QString escapePath = mount + QStringLiteral("/Contents/Test/escape.mp3");
    const bool escapeLinkCreated = createFileSymlink(outsidePath, escapePath);
    ok &= require(escapeLinkCreated, "create file symlink escape fixture");
    ok &= require(escapeLinkCreated
                      && rekordbox::DeviceSource::resolveContainedPath(
                             mount, QStringLiteral("Contents/Test/escape.mp3")).isEmpty(),
                  "symlink escape rejected");

    QByteArray invalidPdb = pdb;
    putLe32(invalidPdb, 4, 123);
    const QString invalidPdbPath = temp.path() + QStringLiteral("/invalid.pdb");
    saveFile(invalidPdbPath, invalidPdb);
    ok &= require(!rekordbox::PdbReader{}.readReadOnly(invalidPdbPath).ok,
                  "invalid PDB page size rejected");
    QByteArray badOffset = pdb;
    putLe16(badOffset, 4096 + 40 + 94 + 17 * 2, 0xffffU);
    const QString badOffsetPath = temp.path() + QStringLiteral("/bad-offset.pdb");
    saveFile(badOffsetPath, badOffset);
    ok &= require(!rekordbox::PdbReader{}.readReadOnly(badOffsetPath).ok,
                  "invalid PDB string offset rejected");
    QByteArray hugeCount = pdb;
    putLe24(hugeCount, 4096 + 24, 0xffffffU);
    const QString hugeCountPath = temp.path() + QStringLiteral("/huge-count.pdb");
    saveFile(hugeCountPath, hugeCount);
    ok &= require(!rekordbox::PdbReader{}.readReadOnly(hugeCountPath).ok,
                  "huge PDB row count rejected");
    QVector<QByteArray> cycleRows;
    for (quint32 i = 0; i < 17; ++i)
        cycleRows.append(nameRow(1, 100 + i, QStringLiteral("Genre %1").arg(i)));
    QByteArray cyclicPdb = pdbFixture({TableFixture{1, std::move(cycleRows)}});
    putLe32(cyclicPdb, 4096 + 12, 1); // first page links to itself, last page is 2
    const QString cyclicPdbPath = temp.path() + QStringLiteral("/cyclic.pdb");
    saveFile(cyclicPdbPath, cyclicPdb);
    ok &= require(!rekordbox::PdbReader{}.readReadOnly(cyclicPdbPath).ok,
                  "cyclic PDB page chain rejected");
    const QString truncatedPdbPath = temp.path() + QStringLiteral("/truncated.pdb");
    saveFile(truncatedPdbPath, pdb.left(20));
    ok &= require(!rekordbox::PdbReader{}.readReadOnly(truncatedPdbPath).ok,
                  "truncated PDB rejected");
    QByteArray invalidAnlz = datFixture();
    putBe32(invalidAnlz, 12 + 8, 0xffffffffU);
    const QString invalidAnlzPath = temp.path() + QStringLiteral("/invalid.DAT");
    saveFile(invalidAnlzPath, invalidAnlz);
    ok &= require(!rekordbox::AnalysisReader{}.readReadOnly(invalidAnlzPath).ok,
                  "invalid ANLZ section length rejected");
    const QString truncatedAnlzPath = temp.path() + QStringLiteral("/truncated.DAT");
    saveFile(truncatedAnlzPath, datFixture().left(11));
    ok &= require(!rekordbox::AnalysisReader{}.readReadOnly(truncatedAnlzPath).ok,
                  "truncated ANLZ rejected");
    QByteArray trailingAnlz = datFixture();
    trailingAnlz.append("trailing-garbage");
    const QString trailingAnlzPath = temp.path() + QStringLiteral("/trailing.DAT");
    saveFile(trailingAnlzPath, trailingAnlz);
    ok &= require(!rekordbox::AnalysisReader{}.readReadOnly(trailingAnlzPath).ok,
                  "ANLZ bytes beyond declared length rejected");

    const QByteArray beforeHash = QCryptographicHash::hash(pdb, QCryptographicHash::Sha256);
    QDirIterator readOnlyIt(mount, QDir::AllEntries | QDir::NoDotAndDotDot,
                            QDirIterator::Subdirectories);
    QStringList directories;
    while (readOnlyIt.hasNext()) {
        const QString path = readOnlyIt.next();
        const QFileInfo info(path);
        if (info.isDir()) {
            directories.prepend(path);
        } else {
            QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ReadGroup
                                            | QFileDevice::ReadOther);
        }
    }
    for (const QString& path : directories)
        QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::ExeOwner
                                       | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                       | QFileDevice::ReadOther | QFileDevice::ExeOther);
    QFile::setPermissions(mount, QFileDevice::ReadOwner | QFileDevice::ExeOwner
                                   | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                                   | QFileDevice::ReadOther | QFileDevice::ExeOther);

    const auto source = rekordbox::DeviceSource{}.readIndexReadOnly(
        mount, QStringLiteral("golden-device"));
    ok &= require(source.ok && source.index.tracks.size() == 2,
                  "0444/0555 device fixture parsed");
    ok &= require(source.index.tracks.at(0).audioPath.endsWith(
                      QStringLiteral("/Contents/Test/test.mp3"))
                      && source.index.tracks.at(0).audioPathRecovered
                      && source.index.tracks.at(0).analysisPath.endsWith(
                          QStringLiteral("/PIONEER/USBANLZ/000/ANLZ0000.DAT"))
                      && source.index.tracks.at(0).artworkPath.endsWith(
                          QStringLiteral("/PIONEER/ART/cover.jpg")),
                  "resolved audio, analysis and artwork paths");
    rekordbox::Track media;
    media.relativeAudioPath = QStringLiteral("/contents/test/%74est.mp3");
    media.relativeArtworkPath = QStringLiteral("/pioneer/art/%63over.jpg");
    rekordbox::DeviceSource::resolveTrackMedia(mount, media);
    ok &= require(!media.audioPath.isEmpty() && !media.artworkPath.isEmpty()
                      && media.audioPathError.isEmpty(),
                  "percent-encoded and case-mismatched export media paths resolve together");
    media.relativeAudioPath = QStringLiteral("/Contents/Test/gone.flac");
    rekordbox::DeviceSource::resolveTrackMedia(mount, media);
    ok &= require(media.audioPath.isEmpty() && media.audioPathError.contains(QStringLiteral("gone.flac"))
                      && media.audioPathError.contains(QStringLiteral("not found")),
                  "missing USB media reports the exact export path");
    {
        QTemporaryDir relocated;
        const auto path = relocated.filePath(QStringLiteral("Contents/Neue Musik/Café Mix.mp3"));
        QDir().mkpath(QFileInfo(path).path());
        ok &= require(saveFile(path, QByteArray("audio")), "write audio fixture with spaces and accents");
        rekordbox::Track track;
        track.relativeAudioPath = QStringLiteral("/Contents/Neue\u00a0 Musik/Cafe\u0301\u00a0Mix.mp3");
        rekordbox::DeviceSource::resolveTrackMedia(relocated.path(), track);
        ok &= require(track.audioPath == QFileInfo(path).canonicalFilePath() && !track.audioPathRecovered,
                      "resolve different Unicode normalization and whitespace in filenames and folders");
        track.relativeAudioPath = QStringLiteral("file:///E:/Contents/Neue%20Musik/Caf%C3%A9%20Mix.mp3");
        rekordbox::DeviceSource::resolveTrackMedia(relocated.path(), track);
        ok &= require(track.audioPath == QFileInfo(path).canonicalFilePath() && !track.audioPathRecovered,
                      "resolve a file URL with its old drive prefix");
        track.relativeAudioPath = QString::fromLatin1(QStringLiteral("/Contents/Neue Musik/Café Mix.mp3").toUtf8());
        rekordbox::DeviceSource::resolveTrackMedia(relocated.path(), track);
        ok &= require(track.audioPath == QFileInfo(path).canonicalFilePath() && !track.audioPathRecovered,
                      "recover UTF-8 bytes that were read as Latin-1 in an export path");
        const auto literal = relocated.filePath(QStringLiteral("Contents/Neue Musik/Café%20Mix.mp3"));
        ok &= require(saveFile(literal, QByteArray("literal percent audio")), "write a literal percent escape in a filename");
        track.relativeAudioPath = QStringLiteral("/Contents/Neue Musik/CAFÉ%20Mix.mp3");
        rekordbox::DeviceSource::resolveTrackMedia(relocated.path(), track);
        ok &= require(track.audioPath == QFileInfo(literal).canonicalFilePath(),
                      "prefer a literal filename over percent decoding");

        const auto duplicate = relocated.filePath(QStringLiteral("Other/Café Mix.mp3"));
        QDir().mkpath(QFileInfo(duplicate).path());
        ok &= require(saveFile(duplicate, QByteArray("other audio")), "write duplicate filename in another folder");
        track.relativeAudioPath = QStringLiteral("/Contents/Old Folder/Café Mix.mp3");
        rekordbox::DeviceSource::resolveTrackMedia(relocated.path(), track);
        ok &= require(track.audioPath.isEmpty() && track.audioPathError.contains(QStringLiteral("several USB files")),
                      "refuse to guess between two paths with the same filename");
        track.relativeAudioPath = QStringLiteral("/../Other/Café Mix.mp3");
        rekordbox::DeviceSource::resolveTrackMedia(relocated.path(), track);
        ok &= require(track.audioPath.isEmpty() && track.audioPathError.contains(QStringLiteral("Invalid path")),
                      "reject a parent traversal before filename recovery");
    }
    ok &= require(source.index.tracks.at(0).sourceAwareId
                      == QStringLiteral("rekordbox:golden-device:1001"),
                  "source-aware track id");

    const QString genericMount = temp.path() + QStringLiteral("/GENERIC_USB");
    const QString plusMount = temp.path() + QStringLiteral("/DLP_USB");
    QDir().mkpath(genericMount);
    QDir().mkpath(plusMount + QStringLiteral("/PIONEER/rekordbox"));
    const QString identityDb =
        plusMount + QStringLiteral("/PIONEER/rekordbox/exportLibrary.db");

    // The colour palette is fixed regardless of whether this build can open an
    // encrypted device database, so it is checked unconditionally. The mapping
    // was verified against a device exported with purple, which stores 8, and
    // one left on the default, which stores 0.
    using rekordbox::DeviceColor;
    using rekordbox::DeviceIdentityReader;
    ok &= require(DeviceIdentityReader::colorFromType(0) == DeviceColor::None
                      && DeviceIdentityReader::colorFromType(8) == DeviceColor::Purple
                      && DeviceIdentityReader::colorFromType(6) == DeviceColor::Aqua,
                  "background colour type maps to the palette");
    ok &= require(DeviceIdentityReader::colorFromType(999) == DeviceColor::Unknown
                      && DeviceIdentityReader::colorFromType(-1) == DeviceColor::Unknown
                      && DeviceIdentityReader::colorHex(DeviceColor::Unknown).isEmpty()
                      && DeviceIdentityReader::colorHex(DeviceColor::None).isEmpty(),
                  "unknown colour type stays neutral instead of crashing");
    ok &= require(DeviceIdentityReader::colorHex(DeviceColor::Purple)
                      == QStringLiteral("#AF52DE"),
                  "palette entry has a display colour");

    // A device that carries no identity at all — the reader must stay quiet
    // rather than invent a name.
    ok &= require(DeviceIdentityReader{}.readReadOnly(genericMount).name.isEmpty()
                      && DeviceIdentityReader{}
                             .readReadOnly(QStringLiteral("/nonexistent-mount"))
                             .name.isEmpty(),
                  "device without an identity database reads as empty");

#ifdef BROCKDJ_HAVE_SQLCIPHER
    ok &= require(writeIdentityFixture(identityDb, QStringLiteral("TIMO USB"), 8),
                  "write encrypted device identity fixture");
    {
        const rekordbox::DeviceIdentity identity =
            DeviceIdentityReader{}.readReadOnly(plusMount);
        ok &= require(identity.name == QStringLiteral("TIMO USB"),
                      "device name is read from the identity database");
        ok &= require(identity.color == DeviceColor::Purple && identity.rawColorType == 8,
                      "background colour is read and the raw value preserved");
    }

    // The reader must work on a medium that is genuinely not writable, and must
    // not leave a journal, WAL or temporary file behind next to the database.
    {
        const QString dbDir = plusMount + QStringLiteral("/PIONEER/rekordbox");
        QFile::setPermissions(identityDb, QFile::ReadOwner | QFile::ReadGroup);
        QFile::setPermissions(dbDir, QFile::ReadOwner | QFile::ExeOwner
                                         | QFile::ReadGroup | QFile::ExeGroup);
        const rekordbox::DeviceIdentity identity =
            DeviceIdentityReader{}.readReadOnly(plusMount);
        const QStringList leftovers =
            QDir(dbDir).entryList(QDir::Files | QDir::Hidden | QDir::System);
        QFile::setPermissions(dbDir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
                                         | QFile::ReadGroup | QFile::ExeGroup);
        QFile::setPermissions(identityDb, QFile::ReadOwner | QFile::WriteOwner
                                              | QFile::ReadGroup);
        ok &= require(identity.name == QStringLiteral("TIMO USB"),
                      "identity is readable from a read-only medium");
        ok &= require(leftovers == QStringList {QStringLiteral("exportLibrary.db")},
                      "no journal, WAL or temporary file is created on the device");
    }
#else
    ok &= require(saveFile(identityDb, QByteArray("read-only detection fixture")),
                  "write Device Library Plus signature fixture");
    ok &= require(!DeviceIdentityReader::isSupported(),
                  "identity reader reports itself unavailable without SQLCipher");
#endif
    {
        DeviceLibraryManager systemDeviceManager(false, nullptr);
        QVariantMap systemVolume {
            {QStringLiteral("device"), QStringLiteral("/dev/brockdj-test1")},
            {QStringLiteral("name"), QStringLiteral("TEST USB")},
            {QStringLiteral("fileSystemType"), QStringLiteral("vfat")},
            {QStringLiteral("objectPath"),
             QStringLiteral("/org/freedesktop/UDisks2/block_devices/brockdj_test1")},
            {QStringLiteral("driveObjectPath"),
             QStringLiteral("/org/freedesktop/UDisks2/drives/brockdj_test")},
            {QStringLiteral("canPowerOff"), true},
            {QStringLiteral("ejectable"), true}
        };
        systemDeviceManager.inspectTestSystemDevices(QVariantList {systemVolume});
        const QVariantMap unmounted = systemDeviceManager.devices().front().toMap();
        const QString systemDeviceId = unmounted.value(QStringLiteral("id")).toString();
        systemDeviceManager.chooseDevice(systemDeviceId);
        ok &= require(!unmounted.value(QStringLiteral("mounted")).toBool()
                          && unmounted.value(QStringLiteral("canMount")).toBool()
                          && !unmounted.value(QStringLiteral("canEject")).toBool()
                          && unmounted.value(QStringLiteral("actionLabel"))
                                 == QStringLiteral("MOUNT")
                          && !systemDeviceManager.selectedDeviceReady(),
                      "unmounted USB is visible with a mount action");

        systemVolume.insert(QStringLiteral("mountPath"), genericMount);
        systemDeviceManager.inspectTestSystemDevices(QVariantList {systemVolume});
        const QVariantMap mounted = systemDeviceManager.devices().front().toMap();
        ok &= require(mounted.value(QStringLiteral("id")).toString() == systemDeviceId
                          && mounted.value(QStringLiteral("mounted")).toBool()
                          && !mounted.value(QStringLiteral("canMount")).toBool()
                          && mounted.value(QStringLiteral("canEject")).toBool()
                          && mounted.value(QStringLiteral("actionLabel"))
                                 == QStringLiteral("EJECT")
                          && systemDeviceManager.selectedDeviceReady(),
                      "mounted USB keeps its stable identity and exposes eject");
        bool cacheReady = false;
        bool ejected = false;
        int backendCalls = 0;
        systemDeviceManager.setEjectGuard([&](const QString&, const QString&) -> std::optional<QString> {
            return cacheReady ? std::optional<QString>(QString{}) : std::nullopt;
        });
        systemDeviceManager.setEjectBackendForTesting([&](const QString&) {
            ++backendCalls;
            return QString{};
        });
        QObject::connect(&systemDeviceManager, &DeviceLibraryManager::deviceEjectFinished,
            [&](const QString& id, bool success) { ejected = success && id == systemDeviceId; });
        systemDeviceManager.ejectDevice(systemDeviceId);
        systemDeviceManager.ejectDevice(systemDeviceId);
        ok &= require(systemDeviceManager.devices().front().toMap().value("operationPending").toBool()
                          && backendCalls == 0, "eject waits for the cache and ignores duplicate requests");
        cacheReady = true;
        QElapsedTimer ejectWait;
        ejectWait.start();
        while (!ejected && ejectWait.elapsed() < 2000) {
            QCoreApplication::processEvents();
            QThread::msleep(5);
        }
        ok &= require(ejected && backendCalls == 1
                          && systemDeviceManager.statusMessage() == QStringLiteral("Safe to remove"),
                      "a ready cache allows exactly one confirmed system eject");
    }
    {
        DeviceLibraryManager classificationManager(false, nullptr);
        classificationManager.inspectTestMounts({genericMount, plusMount});
        bool foundGeneric = false;
        bool foundPlus = false;
        bool profilePublished = false;
        bool profileFallback = false;
        for (const QVariant& value : classificationManager.devices()) {
            const QVariantMap device = value.toMap();
            // The identity fixture sits on the Device Library Plus mount, so
            // the generic one doubles as the "never named" case.
            if (device.value(QStringLiteral("libraryType")) == QStringLiteral("genericUsb")) {
                profileFallback =
                    device.value(QStringLiteral("libraryName")).toString().isEmpty()
                    && device.value(QStringLiteral("color")).toString().isEmpty()
                    && device.value(QStringLiteral("name")).toString()
                           == device.value(QStringLiteral("volumeLabel")).toString()
                    && device.value(QStringLiteral("name")) == QStringLiteral("GENERIC_USB");
            } else {
                // Show the physical volume and exporting-library names together
                // so a DJ can identify the actual USB device and its profile.
                profilePublished =
                    device.value(QStringLiteral("volumeLabel")) == QStringLiteral("DLP_USB")
                    && (DeviceIdentityReader::isSupported()
                            ? (device.value(QStringLiteral("libraryName"))
                                   == QStringLiteral("TIMO USB")
                               && device.value(QStringLiteral("name"))
                                   == QStringLiteral("DLP_USB / TIMO USB")
                               && device.value(QStringLiteral("color"))
                                   == QStringLiteral("#AF52DE"))
                            : (device.value(QStringLiteral("libraryName")).toString().isEmpty()
                               && device.value(QStringLiteral("name"))
                                   == QStringLiteral("DLP_USB")));
            }
            foundGeneric = foundGeneric
                || (device.value(QStringLiteral("badge")) == QStringLiteral("USB")
                    && device.value(QStringLiteral("libraryType"))
                           == QStringLiteral("genericUsb"));
            foundPlus = foundPlus
                || (device.value(QStringLiteral("badge")) == QStringLiteral("LIBRARY")
                    && device.value(QStringLiteral("libraryType"))
                           == QStringLiteral("rekordboxDeviceLibraryPlus")
                    && !device.value(QStringLiteral("status")).toString().isEmpty());
        }
        ok &= require(foundGeneric, "generic USB classification");
        ok &= require(foundPlus, "Device Library Plus detection and safe status");
        ok &= require(profilePublished,
                      "device identity name and colour reach the device list");
        ok &= require(profileFallback,
                      "device without an identity shows its volume label");
    }

    DeviceLibraryManager manager(false, nullptr);
    int removalCount = 0;
    QObject::connect(&manager, &DeviceLibraryManager::deviceRemoved,
                     [&removalCount](const QString&) { ++removalCount; });
    manager.inspectTestMounts({mount});
    ok &= require(manager.devices().size() == 1
                      && manager.devices().at(0).toMap().value(QStringLiteral("badge"))
                             == QStringLiteral("LIBRARY"),
                  "hotplug Rekordbox classification");
    QElapsedTimer wait;
    wait.start();
    while (wait.elapsed() < 5000
           && manager.devices().at(0).toMap().value(QStringLiteral("trackCount")).toInt() != 2) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        QThread::msleep(5);
    }
    const QString managerDeviceId = manager.devices().at(0).toMap()
                                        .value(QStringLiteral("id")).toString();
    manager.chooseDevice(managerDeviceId);
    ok &= require(manager.currentTracks().isEmpty()
                      && manager.selectedViewName() == manager.selectedDeviceName()
                      && manager.currentPlaylists().size() == 2,
                  "device root exposes All Tracks and Playlists navigation");
    const QVariantList playlistNavigation = manager.currentPlaylists();
    QVariantMap rootFolder;
    QVariantMap childPlaylist;
    for (const QVariant& playlistValue : playlistNavigation) {
        const QVariantMap playlist = playlistValue.toMap();
        if (playlist.value(QStringLiteral("id")) == QStringLiteral("500"))
            rootFolder = playlist;
        else if (playlist.value(QStringLiteral("id")) == QStringLiteral("501"))
            childPlaylist = playlist;
    }
    ok &= require(rootFolder.value(QStringLiteral("folder")).toBool()
                      && rootFolder.value(QStringLiteral("parentId")).toString().isEmpty()
                      && childPlaylist.value(QStringLiteral("parentId"))
                             == QStringLiteral("500")
                      && !childPlaylist.value(QStringLiteral("folder")).toBool()
                      && childPlaylist.value(QStringLiteral("sortOrder")).toInt() == 1,
                  "device playlists expose ordered parent-child navigation");
    manager.chooseTracks();
    ok &= require(manager.currentTracks().size() == 2
                      && manager.selectedViewName() == QStringLiteral("All Tracks"),
                  "All Tracks child publishes the device track model");
    manager.choosePlaylists();
    ok &= require(manager.currentTracks().isEmpty()
                      && manager.selectedViewName() == QStringLiteral("Playlists"),
                  "Playlists child opens without retaining a stale track table");
    manager.choosePlaylist(QStringLiteral("501"));
    ok &= require(manager.currentTracks().size() == 2
                      && manager.currentTracks().at(0).toMap()
                             .value(QStringLiteral("trackId")).toString().endsWith(
                                 QStringLiteral(":1001"))
                      && manager.currentTracks().at(1).toMap()
                             .value(QStringLiteral("trackId")).toString().endsWith(
                                 QStringLiteral(":1002")),
                  "playlist model preserves Rekordbox order");
    manager.setFilterText(QStringLiteral("second"));
    ok &= require(manager.currentTracks().size() == 1
                      && manager.currentTracks().front().toMap()
                             .value(QStringLiteral("title")) == QStringLiteral("Second Ω Track"),
                  "device metadata search filter");
    manager.setFilterText(QString());
    manager.setFilterText(QStringLiteral("Ártist second Ω"));
    ok &= require(manager.currentTracks().size() == 1
                      && manager.currentTracks().front().toMap().value("title") == QStringLiteral("Second Ω Track"),
                  "USB search matches accent-insensitive prefixes across artist and title in any order");
    manager.setFilterText(QString());
    manager.setSort(QStringLiteral("title"), true);
    ok &= require(manager.currentTracks().size() == 2
                      && manager.currentTracks().front().toMap()
                             .value(QStringLiteral("title")) == QStringLiteral("Second Ω Track"),
                  "device UI-side sorting");
    ok &= require(manager.currentArtists().size() == 1
                      && manager.currentAlbums().size() == 1
                      && manager.currentGenres().size() == 1
                      && manager.currentFolders().size() == 2,
                  "device artist/album/genre/folder views");

    bool deckLoadReady = false;
    QVariantMap deckRequest;
    QObject::connect(&manager, &DeviceLibraryManager::deckLoadReady,
                     [&deckLoadReady, &deckRequest](const QString& deck,
                                                    const QVariantMap& request) {
        if (deck == QStringLiteral("B")) {
            deckLoadReady = true;
            deckRequest = request;
        }
    });
    const QString requestedTrack = QStringLiteral("rekordbox:%1:1001").arg(managerDeviceId);
    const auto missingRow = manager.currentTracks().front().toMap();
    ok &= require(missingRow.value(QStringLiteral("filePath")).toString().isEmpty()
                      && missingRow.value(QStringLiteral("loadIssue")).toString().contains(QStringLiteral("second.mp3")),
                  "missing USB audio remains selectable with the export path in its diagnostic");
    QString deckLoadError;
    QObject::connect(&manager, &DeviceLibraryManager::deckLoadFailed,
                     &manager, [&deckLoadError](const QString& deck, const QString& message) {
        if (deck == QStringLiteral("C"))
            deckLoadError = message;
    });
    manager.requestDeckLoad(missingRow.value(QStringLiteral("trackId")).toString(), QStringLiteral("C"));
    wait.restart();
    while (deckLoadError.isEmpty() && wait.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        QThread::msleep(5);
    }
    ok &= require(deckLoadError.contains(QStringLiteral("Second Ω Track"))
                      && deckLoadError.contains(QStringLiteral("/Contents/Test/second.mp3")),
                  "loading a missing USB file reports its track title and path to the correct deck");
    manager.setUsbLibraryAccess(true, true);
    manager.requestDeckLoad(requestedTrack, QStringLiteral("B"));
    wait.restart();
    while (!deckLoadReady && wait.elapsed() < 5000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
        QThread::msleep(5);
    }
    ok &= require(deckLoadReady
                      && deckRequest.value(QStringLiteral("readOnlyExternal")).toBool()
                      && deckRequest.value(QStringLiteral("usbEditSession")).toString().isEmpty()
                      && deckRequest.value(QStringLiteral("filePath")).toString().endsWith(
                          QStringLiteral("/Contents/Test/test.mp3"))
                      && deckRequest.value(QStringLiteral("beats")).toList().size() == 4
                      && deckRequest.value(QStringLiteral("hotCues")).toList().size() == 1
                      && deckRequest.value(QStringLiteral("memoryCues")).toList().size() == 1
                      && deckRequest.value(QStringLiteral("loops")).toList().size() == 1,
                  "indexed track publishes direct read-only deck load request");
    const auto imported = deckRequest.value(QStringLiteral("phrases")).toList();
    ok &= require(imported.size() == 2
                      && imported.front().toMap().value(QStringLiteral("startTime")).toDouble() == 1.0
                      && imported.front().toMap().value(QStringLiteral("endTime")).toDouble() == 1.625
                      && imported.back().toMap().value(QStringLiteral("endTime")).toDouble() == 2.25,
                  "legacy device uses the merged dynamic grid for exact phrase times");
    QFile phraseFile(extPath);
    ok &= require(phraseFile.open(QIODevice::ReadOnly) && phraseFile.readAll() == ext,
                  "legacy phrase import did not modify the EXT sidecar");
    phraseFile.close();
    // AnalysisCache rechecks sidecar identity before a later deck load.
    QFile::setPermissions(extPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    for (const auto& unavailable : {analysisFile({extendedCueSection()}),
                                    analysisFile({extendedCueSection(), maskedPhraseSection(9)})}) {
        ok &= require(saveFile(extPath, unavailable), "replace fixture with unusable phrases");
        deckLoadReady = false;
        manager.requestDeckLoad(requestedTrack, QStringLiteral("B"));
        wait.restart();
        while (!deckLoadReady && wait.elapsed() < 5000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
            QThread::msleep(5);
        }
        ok &= require(deckLoadReady && deckRequest.value(QStringLiteral("phrases")).toList().isEmpty()
                          && deckRequest.value(QStringLiteral("beats")).toList().size() == 4
                          && deckRequest.value(QStringLiteral("hotCues")).toList().size() == 1,
                      "missing or out-of-grid phrases preserve the usable USB track data");
    }
    manager.inspectTestMounts({});
    ok &= require(manager.devices().isEmpty() && manager.currentTracks().isEmpty()
                      && manager.selectedDeviceId().isEmpty() && removalCount == 1,
                  "hot-unplug clears device and selected rows");
    // Re-open through one persistent handle for an unambiguous mutation check.
    QFile verifyPdb(pdbPath);
    const bool verifyOpened = verifyPdb.open(QIODevice::ReadOnly);
    ok &= require(verifyOpened, "re-open export.pdb for mutation check");
    ok &= require(verifyOpened
                      && QCryptographicHash::hash(verifyPdb.readAll(), QCryptographicHash::Sha256)
                             == beforeHash,
                  "device scan did not mutate export.pdb");
    ok &= require(sourceReadOnlyAudit(), "Rekordbox module read-only source audit");

    // A parser-only 10k-track fixture verifies bounded linear indexing without
    // placing copyrighted Rekordbox data in the repository.
    QVector<QByteArray> manyTracks;
    manyTracks.reserve(10'000);
    for (quint32 i = 0; i < 10'000; ++i) {
        manyTracks.append(trackRow(10'000 + i, QStringLiteral("Track %1").arg(i),
                                   QStringLiteral("/Contents/Test/test.mp3"),
                                   QStringLiteral("/PIONEER/USBANLZ/000/ANLZ0000.DAT")));
    }
    const QString largePdbPath = temp.path() + QStringLiteral("/large.pdb");
    saveFile(largePdbPath, pdbFixture({TableFixture{0, std::move(manyTracks)}}));
    QElapsedTimer parseTimer;
    parseTimer.start();
    const auto large = rekordbox::PdbReader{}.readReadOnly(largePdbPath);
    const qint64 parseMs = parseTimer.elapsed();
    std::cout << "synthetic 10000-track PDB parse: " << parseMs << " ms\n";
#ifdef Q_OS_LINUX
    rusage usage{};
    if (getrusage(RUSAGE_SELF, &usage) == 0)
        std::cout << "test process peak RSS: " << usage.ru_maxrss << " KiB\n";
#endif
    ok &= require(large.ok && large.tracks.size() == 10'000,
                  "10k-track bounded parser fixture");
    ok &= require(parseMs < 15'000, "10k-track parse exceeded safety budget");

    setTreeOwnerWritable(mount);
    ok &= runRekordboxModernTests();
    ok &= runRekordboxPreviewTests();
    ok &= runRekordboxWriteTests(pdbFixture({TableFixture{0, {trackRow(1234,
        QStringLiteral("USB edit test"), QStringLiteral("/Contents/test.wav"),
        QStringLiteral("/PIONEER/USBANLZ/000/ANLZ0000.DAT"), QString{})}}}));
    return ok ? 0 : 1;
}
