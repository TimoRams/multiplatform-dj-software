#include "SongRequestEndpoint.h"

#include <QUrl>

SongRequestEndpoint::SongRequestEndpoint(Sink sink, std::function<qint64()> nowMs)
    : m_sink(std::move(sink))
    , m_now(std::move(nowMs))
{
}

QString SongRequestEndpoint::escapeHtml(const QString& text)
{
    QString out;
    out.reserve(text.size() + 8);
    for (const QChar c : text) {
        switch (c.unicode()) {
        case '&': out += QStringLiteral("&amp;"); break;
        case '<': out += QStringLiteral("&lt;"); break;
        case '>': out += QStringLiteral("&gt;"); break;
        case '"': out += QStringLiteral("&quot;"); break;
        case '\'': out += QStringLiteral("&#39;"); break;
        default: out += c;
        }
    }
    return out;
}

QHash<QString, QString> SongRequestEndpoint::parseForm(const QByteArray& body, int maxLength)
{
    QHash<QString, QString> fields;
    for (const QByteArray& pair : body.split('&')) {
        const int eq = pair.indexOf('=');
        if (eq <= 0)
            continue;
        const QString key = QUrl::fromPercentEncoding(pair.left(eq)).left(32);
        QByteArray value = pair.mid(eq + 1);
        value.replace('+', ' ');
        if ((key == QLatin1String("text") || key == QLatin1String("name") || key == QLatin1String("pick")) && !fields.contains(key))
            fields.insert(key, QUrl::fromPercentEncoding(value).left(maxLength));
    }
    return fields;
}

QString SongRequestEndpoint::wishListHtml(const QString& client, bool german, bool* open) const
{
    *open = false;
    const auto board = m_board ? m_board() : nullptr;
    if (!board)
        return {};
    const auto it = board->constFind(client);
    if (it == board->constEnd() || it->isEmpty())
        return {};
    const auto text = [&](const QString& status) -> QString {
        if (status == QLatin1String("available"))
            return german ? QStringLiteral("\u2713 Haben wir! Der DJ kann ihn spielen.") : QStringLiteral("\u2713 We have it! The DJ can play it.");
        if (status == QLatin1String("missing"))
            return german ? QStringLiteral("Leider nicht in der Library.") : QStringLiteral("Sorry, not in the library.");
        if (status == QLatin1String("played"))
            return german ? QStringLiteral("\u266a Wurde gespielt!") : QStringLiteral("\u266a Has been played!");
        if (status == QLatin1String("dismissed"))
            return german ? QStringLiteral("Wird leider nicht gespielt.") : QStringLiteral("Will not be played, sorry.");
        return german ? QStringLiteral("Beim DJ angekommen.") : QStringLiteral("Received by the DJ.");
    };
    QString html = QStringLiteral("<h2>") + (german ? QStringLiteral("Deine W\u00fcnsche") : QStringLiteral("Your requests"))
        + QStringLiteral("</h2>");
    for (const auto& wish : *it) {
        const QString& status = wish.second;
        if (status == QLatin1String("pending") || status == QLatin1String("available"))
            *open = true;
        html += QStringLiteral("<div class=\"w ") + escapeHtml(status) + QStringLiteral("\"><b>") + escapeHtml(wish.first)
            + QStringLiteral("</b><span>") + escapeHtml(text(status)) + QStringLiteral("</span></div>");
    }
    return html;
}

QByteArray SongRequestEndpoint::page(const QString& message, bool german, const QString& client, const QString& extraHtml,
                                     int refreshSeconds) const
{
    const QString title = m_eventName.isEmpty() ? (german ? QStringLiteral("Musikwunsch") : QStringLiteral("Song request"))
                                                : escapeHtml(m_eventName);
    const QString heading = german ? QStringLiteral("Was soll der DJ spielen?") : QStringLiteral("What should the DJ play?");
    const QString songLabel = german ? QStringLiteral("Titel und K\u00fcnstler") : QStringLiteral("Title and artist");
    const QString nameLabel = german ? QStringLiteral("Dein Name (optional)") : QStringLiteral("Your name (optional)");
    const QString send = german ? QStringLiteral("Wunsch senden") : QStringLiteral("Send request");
    bool openWishes = false;
    const QString wishList = wishListHtml(client, german, &openWishes);
    QString html;
    html += QStringLiteral("<!doctype html><html lang=\"") + (german ? "de" : "en")
        + QStringLiteral("\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">")
        + (refreshSeconds > 0 || openWishes
               ? QStringLiteral("<meta http-equiv=\"refresh\" content=\"") + QString::number(refreshSeconds > 0 ? refreshSeconds : 20)
                     + QStringLiteral(";url=/\">")
               : QString())
        + QStringLiteral("<title>") + title + QStringLiteral("</title><style>"
          "body{margin:0;background:#101114;color:#e8e9ec;font:16px system-ui,sans-serif;display:flex;justify-content:center}"
          "main{width:100%;max-width:420px;padding:24px 18px}h1{font-size:20px;margin:0 0 4px}"
          "p{color:#9aa0a8;margin:0 0 20px}label{display:block;font-size:13px;color:#9aa0a8;margin:14px 0 6px}"
          "input{width:100%;box-sizing:border-box;padding:12px;font-size:16px;color:#fff;background:#1b1d22;border:1px solid #333840;border-radius:8px}"
          "button{margin-top:20px;width:100%;padding:13px;font-size:16px;font-weight:600;color:#101114;background:#ffb43a;border:0;border-radius:8px}"
          ".m{padding:10px 12px;border-radius:8px;background:#1b1d22;margin-bottom:16px}"
          "h2{font-size:15px;margin:26px 0 8px;color:#9aa0a8}"
          ".w{padding:10px 12px;border-radius:8px;background:#1b1d22;margin-bottom:8px;border-left:4px solid #555b66}"
          ".w b{display:block;font-weight:600}.w span{font-size:13px;color:#9aa0a8}"
          ".w.available{border-color:#3ecf72}.w.played{border-color:#ffb43a}.w.missing,.w.dismissed{border-color:#e05555}"
          ".s{margin-top:8px;background:#26292f;color:#e8e9ec;text-align:left;font-weight:500}"
          "</style></head><body><main><h1>") + title + QStringLiteral("</h1><p>") + heading + QStringLiteral("</p>");
    if (!message.isEmpty())
        html += QStringLiteral("<div class=\"m\">") + escapeHtml(message) + QStringLiteral("</div>");
    html += extraHtml;
    if (m_closed.isEmpty()) {
        html += QStringLiteral("<form method=\"post\" action=\"/request\" autocomplete=\"off\"><label for=\"t\">") + songLabel
            + QStringLiteral("</label><input id=\"t\" name=\"text\" maxlength=\"120\" required><label for=\"n\">") + nameLabel
            + QStringLiteral("</label><input id=\"n\" name=\"name\" maxlength=\"24\"><button type=\"submit\">") + send
            + QStringLiteral("</button></form>");
    }
    html += wishList;
    html += QStringLiteral("</main></body></html>");
    return html.toUtf8();
}

SongRequestEndpoint::Reply SongRequestEndpoint::handle(const QByteArray& method, const QByteArray& target,
                                                       const QByteArray& body, const QString& client,
                                                       const QByteArray& acceptLanguage)
{
    const bool german = acceptLanguage.left(2).toLower() == "de";
    const QByteArray path = target.left(target.indexOf('?') >= 0 ? target.indexOf('?') : target.size());
    const QByteArray query = target.indexOf('?') >= 0 ? target.mid(target.indexOf('?') + 1) : QByteArray();

    if (path == "/") {
        if (method != "GET" && method != "HEAD")
            return {405, "text/plain; charset=utf-8", "Method not allowed", {}};
        QString message;
        if (!m_closed.isEmpty())
            message = m_closed;
        else if (query == "ok=1")
            message = german ? QStringLiteral("Danke! Dein Wunsch ist beim DJ.") : QStringLiteral("Thanks! Your request reached the DJ.");
        else if (query == "wait=1")
            message = german ? QStringLiteral("Bitte kurz warten, bevor du den n\u00e4chsten Wunsch sendest.")
                             : QStringLiteral("Please wait a moment before the next request.");
        else if (query == "bad=1")
            message = german ? QStringLiteral("Das konnte ich nicht lesen. Bitte Titel und K\u00fcnstler eintragen.")
                             : QStringLiteral("That did not work. Please enter title and artist.");
        // Right after sending, the wish reaches the list a moment later: look again once after two seconds.
        return {200, "text/html; charset=utf-8", page(message, german, client, {}, query == "ok=1" ? 2 : 0), {}};
    }
    if (path == "/request") {
        if (method != "POST")
            return {405, "text/plain; charset=utf-8", "Method not allowed", {}};
        if (!m_closed.isEmpty() || body.size() > kMaxBody)
            return {303, {}, {}, "/?bad=1"};
        const qint64 now = m_now();
        const auto form = parseForm(body);
        if (m_mode == Mode::LibraryOnly && m_index && m_index() && m_index()->size() > 0)
            return handleLibraryRequest(form, client, german);
        if (m_lastByClient.value(client, -kMinIntervalMs) + kMinIntervalMs > now)
            return {303, {}, {}, "/?wait=1"};
        const QString text = form.value(QStringLiteral("text")).trimmed();
        if (text.size() < 2)
            return {303, {}, {}, "/?bad=1"};
        if (m_lastByClient.size() > 2048)
            m_lastByClient.clear();
        m_lastByClient.insert(client, now);
        if (m_sink)
            m_sink(text, form.value(QStringLiteral("name")), client, {});
        return {303, {}, {}, "/?ok=1"};
    }
    return {404, "text/plain; charset=utf-8", "Not found", {}};
}

SongRequestEndpoint::Reply SongRequestEndpoint::handleLibraryRequest(const QHash<QString, QString>& form,
                                                                     const QString& client, bool german)
{
    const qint64 now = m_now();
    const auto index = m_index();
    const auto answer = [&](const QString& message, const QString& extra = {}, int refresh = 0) {
        return Reply{200, "text/html; charset=utf-8", page(message, german, client, extra, refresh), {}};
    };
    const QString name = form.value(QStringLiteral("name"));
    const auto accept = [&](int track) {
        const QString label = SongIndex::label(index->track(track));
        // A confirmed wish also counts against the normal limit (one every few seconds per guest).
        if (m_lastByClient.value(client, -kMinIntervalMs) + kMinIntervalMs > now)
            return Reply{303, {}, {}, "/?wait=1"};
        if (m_lastByClient.size() > 2048)
            m_lastByClient.clear();
        m_lastByClient.insert(client, now);
        if (m_sink)
            m_sink(label, name, client, index->track(track).id);
        return answer((german ? QStringLiteral("Gute Wahl! Den haben wir: ") : QStringLiteral("Good pick! We have it: ")) + label
                      + (german ? QStringLiteral(". Er steht auf der Wunschliste.") : QStringLiteral(". It is on the request list.")),
                      {}, 2);
    };

    // One tap on a suggestion: the id must be a track of the library, nothing else is accepted.
    const QString pick = form.value(QStringLiteral("pick"));
    if (!pick.isEmpty()) {
        const int track = index->indexOfId(pick);
        return track >= 0 ? accept(track) : Reply{303, {}, {}, "/?bad=1"};
    }
    const QString text = form.value(QStringLiteral("text")).trimmed();
    if (text.size() < 2)
        return {303, {}, {}, "/?bad=1"};
    if (m_lastLookupByClient.value(client, -kMinLookupIntervalMs) + kMinLookupIntervalMs > now)
        return {303, {}, {}, "/?wait=1"};
    if (m_lastLookupByClient.size() > 2048)
        m_lastLookupByClient.clear();
    m_lastLookupByClient.insert(client, now);

    const auto result = index->find(text, 3);
    if (result.verdict == SongIndex::Verdict::Found)
        return accept(result.matches.front().track);
    if (result.verdict == SongIndex::Verdict::Possible) {
        QString extra = QStringLiteral("<form method=\"post\" action=\"/request\">");
        extra += QStringLiteral("<input type=\"hidden\" name=\"name\" value=\"") + escapeHtml(name.left(24)) + QStringLiteral("\">");
        for (const auto& m : result.matches) {
            const LibraryTrack& t = index->track(m.track);
            extra += QStringLiteral("<button class=\"s\" type=\"submit\" name=\"pick\" value=\"") + escapeHtml(t.id) + QStringLiteral("\">")
                + escapeHtml(SongIndex::label(t)) + QStringLiteral("</button>");
        }
        extra += QStringLiteral("</form>");
        return answer(german ? QStringLiteral("Meintest du einen davon?") : QStringLiteral("Did you mean one of these?"), extra);
    }
    return answer(german ? QStringLiteral("Den Song haben wir leider nicht. Versuch einen anderen!")
                         : QStringLiteral("Sorry, we do not have that song. Try another one!"));
}

QByteArray SongRequestEndpoint::serialize(const Reply& reply, bool headOnly)
{
    static const QHash<int, QByteArray> names{{200, "OK"}, {303, "See Other"}, {400, "Bad Request"}, {404, "Not Found"},
        {405, "Method Not Allowed"}, {408, "Request Timeout"}, {413, "Payload Too Large"}, {431, "Request Header Fields Too Large"},
        {501, "Not Implemented"}, {503, "Service Unavailable"}};
    QByteArray out = "HTTP/1.1 " + QByteArray::number(reply.status) + ' ' + names.value(reply.status, "OK") + "\r\n";
    if (!reply.location.isEmpty())
        out += "Location: " + reply.location + "\r\n";
    if (!reply.contentType.isEmpty())
        out += "Content-Type: " + reply.contentType + "\r\n";
    out += "Content-Length: " + QByteArray::number(reply.body.size()) + "\r\n"
           "Connection: close\r\n"
           "Cache-Control: no-store\r\n"
           "X-Content-Type-Options: nosniff\r\n"
           "Referrer-Policy: no-referrer\r\n"
           "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'\r\n\r\n";
    if (!headOnly)
        out += reply.body;
    return out;
}
