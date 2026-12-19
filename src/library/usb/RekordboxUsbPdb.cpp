// DeviceSQL layout based on rbl-pdb v1.10.0, Copyright (c) 2026 Chris Le.
#include "RekordboxUsbWriterInternal.h"

#include <QDateTime>
#include <QFile>

#include <algorithm>
#include <array>

namespace rekordbox::usb {
namespace {

constexpr int pageSize = 4096;
constexpr int pageHeader = 40;
constexpr int groupSize = 36;
constexpr int tableCount = 20;
constexpr quint32 noPage = 0x03ffffff;

#include "RekordboxUsbBrowseDefaults.inc"

using Rows = QList<QByteArray>;
using Tables = std::array<Rows, tableCount>;

int align4(qsizetype size) { return int((size + 3) & ~qsizetype(3)); }

QByteArray deviceString(const QString& input)
{
    // Track rows must fit on a single page even with long Unicode metadata.
    auto text = input.left(512);
    if (!text.isEmpty() && text.back().isHighSurrogate())
        text.chop(1);
    const bool ascii = std::all_of(text.cbegin(), text.cend(), [](QChar unit) { return unit.unicode() < 128; });
    if (ascii && text.size() < 126)
        return QByteArray(1, char(2 * text.size() + 3)) + text.toLatin1();

    QByteArray encoded(ascii ? 4 + text.size() : 4 + text.size() * 2, '\0');
    encoded[0] = char(ascii ? 0x40 : 0x90);
    littleEndian(encoded, 1, quint16(encoded.size()));
    if (ascii)
        encoded.replace(4, text.size(), text.toLatin1());
    else {
        for (qsizetype index = 0; index < text.size(); ++index)
            littleEndian(encoded, 4 + index * 2, quint16(text.at(index).unicode()));
    }
    return encoded;
}

int appendString(QByteArray& row, const QString& text)
{
    const auto encoded = deviceString(text);
    if (encoded.front() == char(0x40) || encoded.front() == char(0x90))
        row.resize(align4(row.size()), '\0');
    const auto offset = int(row.size());
    row += encoded;
    return offset;
}

QByteArray trackRow(const Track& track, const QString& date)
{
    QByteArray row(0x88, '\0');
    littleEndian(row, 0x00, quint16(0x24));
    littleEndian(row, 0x04, contentLink);
    littleEndian(row, 0x08, track.sampleRate);
    littleEndian(row, 0x10, track.fileSize);
    littleEndian(row, 0x14, track.masterContentId());
    littleEndian(row, 0x18, masterDbId);
    littleEndian(row, 0x20, track.musicalKey);
    littleEndian(row, 0x30, track.bitrate);
    littleEndian(row, 0x38, track.tempo);
    littleEndian(row, 0x3c, track.genre);
    littleEndian(row, 0x40, track.album);
    littleEndian(row, 0x44, track.artist);
    littleEndian(row, 0x48, track.id);
    littleEndian(row, 0x4e, quint16(std::clamp(track.source->playCount, 0, 65535)));
    littleEndian(row, 0x52, track.bitDepth);
    littleEndian(row, 0x54, quint16(track.durationSeconds()));
    littleEndian(row, 0x56, quint16(0x29));
    row[0x58] = char(track.color);
    row[0x59] = char(std::clamp(track.source->rating, 0, 5));
    littleEndian(row, 0x5a, track.fileType);
    littleEndian(row, 0x5c, quint16(3));

    const auto added = track.source->dateAdded > 0
        ? QDateTime::fromSecsSinceEpoch(track.source->dateAdded).date().toString(Qt::ISODate) : date;
    const std::array<QString, 21> values{{
        {}, {}, QStringLiteral("3"), QString(QChar(1)), {}, {}, {}, QStringLiteral("ON"), {}, {}, date,
        {}, {}, {}, track.analysisPath, added, track.source->comment, track.source->title, {}, track.fileName,
        track.audioPath
    }};
    for (size_t slot = 0; slot < values.size(); ++slot) {
        const auto offset = appendString(row, values[slot]);
        littleEndian(row, 0x5e + qsizetype(slot) * 2, quint16(offset));
    }
    return row;
}

template<size_t Size>
Rows browseRows(const std::array<const char*, Size>& hex)
{
    Rows rows;
    for (const auto* row : hex)
        rows.append(QByteArray::fromHex(row));
    return rows;
}

Tables makeTables(const Library& library)
{
    Tables tables;
    std::copy(library.previousRows.begin(), library.previousRows.end(), tables.begin());
    for (const auto& track : library.tracks) {
        tables[0].append(trackRow(track, library.date));
    }
    for (qsizetype index = library.previousRows[1].size(); index < library.genres.size(); ++index) {
        QByteArray row(4, '\0');
        littleEndian(row, 0, quint32(index + 1));
        tables[1].append(row + deviceString(library.genres[index].text));
    }
    for (qsizetype index = library.previousRows[2].size(); index < library.artists.size(); ++index) {
        QByteArray row(10, '\0');
        littleEndian(row, 0, quint16(0x60));
        littleEndian(row, 4, quint32(index + 1));
        row[8] = 3;
        const auto offset = appendString(row, library.artists[index].text);
        row[9] = char(offset);
        tables[2].append(row);
    }
    for (qsizetype index = library.previousRows[3].size(); index < library.albums.size(); ++index) {
        QByteArray row(22, '\0');
        littleEndian(row, 0, quint16(0x80));
        littleEndian(row, 8, library.albums[index].artist);
        littleEndian(row, 12, quint32(index + 1));
        row[20] = 3;
        const auto offset = appendString(row, library.albums[index].text);
        row[21] = char(offset);
        tables[3].append(row);
    }
    for (size_t index = 0; index < keys.size(); ++index) {
        QByteArray row(8, '\0');
        littleEndian(row, 0, quint32(index + 1));
        littleEndian(row, 4, quint32(index + 1));
        tables[5].append(row + deviceString(QString::fromLatin1(keys[index])));
    }
    for (size_t index = 0; index < colors.size(); ++index) {
        QByteArray row(8, '\0');
        row[4] = char(index + 1);
        littleEndian(row, 5, quint16(index + 1));
        tables[6].append(row + deviceString(QString::fromLatin1(colors[index])));
    }

    for (const auto& list : library.playlists) {
        QByteArray playlist(20, '\0');
        littleEndian(playlist, 8, quint32(list.id - 1));
        littleEndian(playlist, 12, quint32(list.id));
        tables[7].append(playlist + deviceString(list.name));
        quint32 order = 0;
        for (auto id : list.trackIds) {
            QByteArray entry(12, '\0');
            littleEndian(entry, 0, ++order);
            littleEndian(entry, 4, id);
            littleEndian(entry, 8, quint32(list.id));
            tables[8].append(entry);
        }
    }
    tables[16] = browseRows(columns);
    tables[17] = browseRows(categories);
    tables[18] = browseRows(sorts);

    QByteArray property(12, '\0');
    littleEndian(property, 0, quint16(0x0280));
    littleEndian(property, 4, quint32(library.tracks.size()));
    property += deviceString(library.date) + QByteArray::fromHex("191e")
        + deviceString(QStringLiteral("1000")) + deviceString(QStringLiteral("BrockDJ")) + QByteArray(8, '\0');
    tables[19].append(property);
    return tables;
}

QByteArray indexPage(quint32 type, quint32 index, bool hasRows)
{
    QByteArray page(pageSize, '\0');
    littleEndian(page, 4, index);
    littleEndian(page, 8, type);
    littleEndian(page, 12, index + 1);
    littleEndian(page, 16, quint32(1));
    page[0x1b] = 0x64;
    littleEndian(page, 0x20, quint32(0x1fff1fff));
    littleEndian(page, 0x24, quint16(0x03ec));
    littleEndian(page, 0x28, index);
    littleEndian(page, 0x2c, hasRows ? index + 1 : noPage);
    littleEndian(page, 0x30, noPage);
    for (int offset = 0x3a; offset < pageSize - 22; offset += 4)
        littleEndian(page, offset, quint32(0xfff81fff));
    littleEndian(page, pageSize - 22, quint16(0x1fff));
    return page;
}

Rows paginate(quint32 type, const Rows& rows)
{
    Rows pages;
    qsizetype next = 0;
    while (next < rows.size()) {
        QByteArray page(pageSize, '\0');
        QList<int> offsets;
        int used = 0;
        while (next < rows.size()) {
            const auto& row = rows.at(next);
            const auto groups = (offsets.size() + 16) / 16;
            if (pageHeader + used + align4(row.size()) + groups * groupSize > pageSize)
                break;
            auto* destination = page.data() + pageHeader + used;
            std::copy(row.cbegin(), row.cend(), destination);
            if (type == 0 || type == 2 || type == 3 || type == 19)
                qToLittleEndian(quint16(offsets.size() * 32), destination + 2);
            offsets.append(used);
            used += align4(row.size());
            ++next;
        }
        if (offsets.isEmpty())
            return {};
        const auto count = int(offsets.size());
        const auto groups = (count + 15) / 16;
        littleEndian(page, 8, type);
        littleEndian(page, 0x18, quint32(count | count << 13));
        page[0x1b] = 0x24;
        littleEndian(page, 0x1c, quint16(pageSize - pageHeader - used - 2 * count - 4 * groups));
        littleEndian(page, 0x1e, quint16(used));
        littleEndian(page, 0x20, quint16(count > 255 ? 1 : count));
        littleEndian(page, 0x22, quint16(count > 255 ? count - 1 : 0));
        for (int group = 0; group < groups; ++group) {
            const auto base = pageSize - group * groupSize;
            const auto entries = std::min(16, count - group * 16);
            const auto mask = quint16((1u << entries) - 1);
            for (int row = 0; row < entries; ++row)
                littleEndian(page, base - 6 - 2 * row, quint16(offsets.at(group * 16 + row)));
            littleEndian(page, base - 4, mask);
            littleEndian(page, base - 2, count <= 255 ? mask : quint16(group == groups - 1 ? 1u << (entries - 1) : 0));
        }
        pages.append(page);
    }
    return pages;
}

} // namespace

// Preserve the original track and lookup rows verbatim. Only accept the
// dense page layout produced by this writer, never compact foreign exports.
QString loadLegacyRows(const QString& path, Library& library)
{
    const auto error = QStringLiteral("Unbekanntes Device-Library-Layout. Keine Änderungen geschrieben.");
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() % pageSize)
        return error;
    const auto header = file.read(pageSize);
    const auto u32 = [](const QByteArray& data, int offset) {
        return qFromLittleEndian<quint32>(data.constData() + offset);
    };
    if (header.size() != pageSize || u32(header, 4) != pageSize || u32(header, 8) != tableCount)
        return error;
    QSet<quint32> visited;
    for (quint32 type = 0; type < 4; ++type) {
        const auto first = u32(header, 36 + type * 16);
        const auto last = u32(header, 40 + type * 16);
        if (first != 1 + type * 2)
            return error;
        if (first == last)
            continue;
        auto pageId = first + 1;
        for (;;) {
            if (visited.contains(pageId) || !file.seek(qint64(pageId) * pageSize))
                return error;
            visited.insert(pageId);
            const auto page = file.read(pageSize);
            if (page.size() != pageSize || u32(page, 4) != pageId || u32(page, 8) != type || page[27] != 0x24)
                return error;
            const auto u16 = [&](int pos) { return qFromLittleEndian<quint16>(page.constData() + pos); };
            const int count = u32(page, 24) & 0x1fff;
            const int used = u16(30);
            if (!count || pageHeader + used + ((count + 15) / 16) * groupSize > pageSize)
                return error;
            const auto offset = [&](int i) { return u16(pageSize - (i / 16) * groupSize - 6 - 2 * (i % 16)); };
            for (int i = 0; i < count; ++i) {
                const int start = offset(i);
                const int end = i + 1 == count ? used : offset(i + 1);
                if (end > used || end - start < 4 || !(u16(pageSize - (i / 16) * groupSize - 4) & (1 << (i % 16))))
                    return error;
                library.previousRows[type].append(page.mid(pageHeader + start, end - start));
            }
            if (pageId == last)
                break;
            pageId = u32(page, 12);
        }
    }
    return {};
}

QString writeLegacyIndex(const QString& path, const Library& library)
{
    const auto tables = makeTables(library);
    const QByteArray blank(pageSize, '\0');
    Rows pages(1 + 2 * tableCount, blank);
    auto header = blank;
    quint32 sequence = 1;
    qsizetype lastUsedPage = 0;
    for (int step = 0; step < tableCount; ++step) {
        const auto type = quint32((step + tableCount - 1) % tableCount); // Property first, then the browse tables.
        const quint32 first = 1 + 2 * type;
        auto data = paginate(type, tables[type]);
        if (data.isEmpty() && !tables[type].isEmpty())
            return QStringLiteral("Ein Eintrag ist zu groß für die ältere Player-Library.");
        pages[first] = indexPage(type, first, !data.isEmpty());
        lastUsedPage = std::max(lastUsedPage, qsizetype(first));
        quint32 current = first;
        quint32 candidate = first + 1;
        if (!data.isEmpty()) {
            current = first + 1;
            for (qsizetype i = 0; i < data.size(); ++i) {
                auto& page = data[i];
                const auto next = quint32(pages.size());
                littleEndian(page, 4, current);
                littleEndian(page, 12, next);
                littleEndian(page, 16, ++sequence);
                pages[current] = page;
                lastUsedPage = std::max(lastUsedPage, qsizetype(current));
                pages.append(blank);
                if (i + 1 < data.size())
                    current = next;
                else
                    candidate = next;
            }
        }
        const int offset = 28 + int(type) * 16;
        littleEndian(header, offset, type);
        littleEndian(header, offset + 4, candidate);
        littleEndian(header, offset + 8, first);
        littleEndian(header, offset + 12, current);
    }
    littleEndian(header, 4, quint32(pageSize));
    littleEndian(header, 8, quint32(tableCount));
    littleEndian(header, 12, quint32(pages.size()));
    littleEndian(header, 16, quint32(1));
    littleEndian(header, 20, sequence + 2);
    pages[0] = header;
    QByteArray output;
    output.reserve((lastUsedPage + 1) * pageSize);
    for (qsizetype page = 0; page <= lastUsedPage; ++page)
        output += pages.at(page);
    return writeFile(path, output);
}

} // namespace rekordbox::usb
