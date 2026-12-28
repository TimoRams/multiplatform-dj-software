#include "SongRequestStore.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>

#include <algorithm>

SongRequestStore::SongRequestStore(QObject* parent)
    : QAbstractListModel(parent)
    , m_now([] { return QDateTime::currentMSecsSinceEpoch(); })
{
    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(1500);
    connect(&m_saveTimer, &QTimer::timeout, this, [this] { save(); });
}

int SongRequestStore::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : static_cast<int>(m_entries.size());
}

QHash<int, QByteArray> SongRequestStore::roleNames() const
{
    return {{IdRole, "requestId"}, {TextRole, "text"}, {RequesterRole, "requester"}, {CreatedRole, "created"},
            {VotesRole, "votes"}, {StatusRole, "status"}, {MatchRole, "matchedTrackId"}, {SuggestionRole, "suggestion"}};
}

QVariant SongRequestStore::data(const QModelIndex& index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size())
        return {};
    const Entry& e = m_entries.at(index.row());
    switch (role) {
    case IdRole: return e.id;
    case TextRole: return e.text;
    case RequesterRole: return e.requester;
    case CreatedRole: return QDateTime::fromMSecsSinceEpoch(e.createdMs);
    case VotesRole: return e.votes;
    case StatusRole: return statusName(e.status);
    case MatchRole: return e.matchedTrackId;
    case SuggestionRole: return e.suggestion;
    default: return {};
    }
}

int SongRequestStore::pendingCount() const
{
    return static_cast<int>(std::count_if(m_entries.begin(), m_entries.end(),
        [](const Entry& e) { return e.status == Status::Pending; }));
}

QString SongRequestStore::statusName(Status status)
{
    switch (status) {
    case Status::Pending: return QStringLiteral("pending");
    case Status::Available: return QStringLiteral("available");
    case Status::Missing: return QStringLiteral("missing");
    case Status::Played: return QStringLiteral("played");
    case Status::Dismissed: return QStringLiteral("dismissed");
    }
    return QStringLiteral("pending");
}

QString SongRequestStore::cleanText(const QString& raw, int maxLength)
{
    QString out;
    out.reserve(std::min<qsizetype>(raw.size(), maxLength * 2));
    bool lastSpace = true; // trims the start
    for (const QChar c : raw) {
        // Control characters, line breaks and the bidi override characters (used to fake text) are dropped.
        if (!c.isSpace()
            && (c.category() == QChar::Other_Control || c.category() == QChar::Other_Format || c.isNonCharacter()))
            continue;
        if (c.isSpace()) {
            if (!lastSpace)
                out += QLatin1Char(' ');
            lastSpace = true;
        } else {
            out += c;
            lastSpace = false;
        }
        if (out.size() >= maxLength)
            break;
    }
    // A cut in the middle of an emoji would leave half a character.
    if (!out.isEmpty() && out.back().isHighSurrogate())
        out.chop(1);
    return out.trimmed();
}

QString SongRequestStore::normalized(const QString& text)
{
    return text.toCaseFolded().simplified();
}

SongRequestStore::Result SongRequestStore::submit(const QString& rawText, const QString& rawName,
                                                  const QString& clientKey)
{
    const QString text = cleanText(rawText, kMaxTextLength);
    if (text.size() < 2)
        return Result::Rejected;
    const QString name = cleanText(rawName, kMaxNameLength);
    const qint64 now = m_now();

    // The same wish again only raises its votes (the DJ sees what many people want).
    const QString key = normalized(text);
    for (int row = 0; row < m_entries.size(); ++row) {
        Entry& e = m_entries[row];
        if ((e.status == Status::Pending || e.status == Status::Available || e.status == Status::Missing)
            && normalized(e.text) == key) {
            if (!clientKey.isEmpty() && e.clientKey == clientKey)
                return Result::Duplicate;
            // Another guest wants it too; that guest may do so once.
            if (m_lastByClient.value(clientKey, -kMinIntervalMs) + kMinIntervalMs > now)
                return Result::TooFast;
            ++e.votes;
            if (!clientKey.isEmpty() && e.otherClients.size() < 50 && !e.otherClients.contains(clientKey))
                e.otherClients << clientKey;
            m_lastByClient.insert(clientKey, now);
            emit dataChanged(index(row), index(row), {VotesRole});
            scheduleSave();
            return Result::Duplicate;
        }
    }

    if (!clientKey.isEmpty()) {
        if (m_lastByClient.value(clientKey, -kMinIntervalMs) + kMinIntervalMs > now)
            return Result::TooFast;
        const auto mine = std::count_if(m_entries.begin(), m_entries.end(), [&](const Entry& e) {
            return e.clientKey == clientKey && e.status == Status::Pending;
        });
        if (mine >= kMaxPendingPerClient)
            return Result::TooMany;
    }
    if (m_entries.size() >= kMaxEntries) {
        // Finished wishes make room first; if there are none the page tells guests the list is full.
        for (int row = 0; row < m_entries.size(); ++row) {
            if (m_entries[row].status == Status::Played || m_entries[row].status == Status::Dismissed) {
                beginRemoveRows({}, row, row);
                m_entries.removeAt(row);
                endRemoveRows();
                break;
            }
        }
        if (m_entries.size() >= kMaxEntries)
            return Result::QueueFull;
    }
    if (m_lastByClient.size() > 4096)
        m_lastByClient.clear();

    Entry e;
    e.id = m_nextId++;
    e.text = text;
    e.requester = name;
    e.createdMs = now;
    e.clientKey = clientKey;
    beginInsertRows({}, static_cast<int>(m_entries.size()), static_cast<int>(m_entries.size()));
    m_entries.push_back(e);
    endInsertRows();
    m_lastAcceptedId = e.id;
    m_lastByClient.insert(clientKey, now);
    emit countChanged();
    emit requestAdded(e.id, e.text);
    scheduleSave();
    return Result::Accepted;
}

int SongRequestStore::indexOfId(int id) const
{
    for (int row = 0; row < m_entries.size(); ++row)
        if (m_entries[row].id == id)
            return row;
    return -1;
}

QString SongRequestStore::textAt(int row) const
{
    return row >= 0 && row < m_entries.size() ? m_entries[row].text : QString();
}

void SongRequestStore::setStatus(int id, int status, const QString& matchedTrackId)
{
    const int row = indexOfId(id);
    if (row < 0 || status < 0 || status > static_cast<int>(Status::Dismissed))
        return;
    m_entries[row].status = static_cast<Status>(status);
    m_entries[row].manual = true;
    if (!matchedTrackId.isEmpty())
        m_entries[row].matchedTrackId = matchedTrackId;
    emit dataChanged(index(row), index(row), {StatusRole, MatchRole});
    emit countChanged();
    scheduleSave();
}

void SongRequestStore::setMatch(int id, Status status, const QString& matchedTrackId, const QString& suggestion)
{
    const int row = indexOfId(id);
    if (row < 0)
        return;
    m_entries[row].status = status;
    m_entries[row].matchedTrackId = matchedTrackId;
    m_entries[row].suggestion = suggestion;
    m_entries[row].manual = false;
    emit dataChanged(index(row), index(row), {StatusRole, MatchRole, SuggestionRole});
    emit countChanged();
    scheduleSave();
}

QString SongRequestStore::matchedTrackIdAt(int row) const
{
    return row >= 0 && row < m_entries.size() ? m_entries[row].matchedTrackId : QString();
}

void SongRequestStore::remove(int id)
{
    const int row = indexOfId(id);
    if (row < 0)
        return;
    beginRemoveRows({}, row, row);
    m_entries.removeAt(row);
    endRemoveRows();
    emit countChanged();
    scheduleSave();
}

void SongRequestStore::clearFinished()
{
    for (int row = static_cast<int>(m_entries.size()) - 1; row >= 0; --row) {
        if (m_entries[row].status == Status::Played || m_entries[row].status == Status::Dismissed) {
            beginRemoveRows({}, row, row);
            m_entries.removeAt(row);
            endRemoveRows();
        }
    }
    emit countChanged();
    scheduleSave();
}

void SongRequestStore::setStorageFile(const QString& path)
{
    m_file = path;
    if (!m_file.isEmpty())
        load();
}

std::shared_ptr<const SongRequestStore::GuestBoard> SongRequestStore::guestBoard() const
{
    auto board = std::make_shared<GuestBoard>();
    constexpr int kPerGuest = 5;
    for (auto it = m_entries.crbegin(); it != m_entries.crend(); ++it) { // newest first
        const GuestWish wish{!it->suggestion.isEmpty() && it->status == Status::Available ? it->suggestion : it->text,
                             statusName(it->status)};
        QStringList guests = it->otherClients;
        if (!it->clientKey.isEmpty())
            guests.prepend(it->clientKey);
        for (const QString& guest : std::as_const(guests)) {
            auto& list = (*board)[guest];
            if (list.size() < kPerGuest)
                list.push_back(wish);
        }
    }
    return board;
}

void SongRequestStore::scheduleSave()
{
    if (!m_file.isEmpty())
        m_saveTimer.start();
}

void SongRequestStore::save() const
{
    if (m_file.isEmpty())
        return;
    QJsonArray list;
    for (const Entry& e : m_entries) {
        list.append(QJsonObject{{"id", e.id}, {"text", e.text}, {"name", e.requester},
                                {"created", static_cast<double>(e.createdMs)}, {"votes", e.votes},
                                {"status", static_cast<int>(e.status)}, {"match", e.matchedTrackId},
                                {"suggestion", e.suggestion}, {"manual", e.manual}});
    }
    QSaveFile file(m_file);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject{{"version", 1}, {"requests", list}}).toJson(QJsonDocument::Compact));
        file.commit();
    }
}

void SongRequestStore::load()
{
    QFile file(m_file);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 4'000'000)
        return;
    const auto root = QJsonDocument::fromJson(file.readAll()).object();
    const auto list = root.value("requests").toArray();
    beginResetModel();
    m_entries.clear();
    for (const auto& value : list) {
        const auto o = value.toObject();
        Entry e;
        e.id = o.value("id").toInt();
        // Whatever is in the file is treated like input from the network: cleaned and bounded.
        e.text = cleanText(o.value("text").toString(), kMaxTextLength);
        if (e.id <= 0 || e.text.isEmpty() || m_entries.size() >= kMaxEntries)
            continue;
        e.requester = cleanText(o.value("name").toString(), kMaxNameLength);
        e.createdMs = static_cast<qint64>(o.value("created").toDouble());
        e.votes = std::clamp(o.value("votes").toInt(1), 1, 100000);
        const int status = o.value("status").toInt();
        e.status = status >= 0 && status <= static_cast<int>(Status::Dismissed) ? static_cast<Status>(status) : Status::Pending;
        e.matchedTrackId = o.value("match").toString().left(200);
        e.suggestion = cleanText(o.value("suggestion").toString(), 200);
        e.manual = o.value("manual").toBool();
        m_nextId = std::max(m_nextId, e.id + 1);
        m_entries.push_back(e);
    }
    endResetModel();
    emit countChanged();
}
