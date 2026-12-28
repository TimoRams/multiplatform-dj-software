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
        if ((key == QLatin1String("text") || key == QLatin1String("name")) && !fields.contains(key))
            fields.insert(key, QUrl::fromPercentEncoding(value).left(maxLength));
    }
    return fields;
}

QByteArray SongRequestEndpoint::page(const QString& message, bool german) const
{
    const QString title = m_eventName.isEmpty() ? (german ? QStringLiteral("Musikwunsch") : QStringLiteral("Song request"))
                                                : escapeHtml(m_eventName);
    const QString heading = german ? QStringLiteral("Was soll der DJ spielen?") : QStringLiteral("What should the DJ play?");
    const QString songLabel = german ? QStringLiteral("Titel und K\u00fcnstler") : QStringLiteral("Title and artist");
    const QString nameLabel = german ? QStringLiteral("Dein Name (optional)") : QStringLiteral("Your name (optional)");
    const QString send = german ? QStringLiteral("Wunsch senden") : QStringLiteral("Send request");
    QString html;
    html += QStringLiteral("<!doctype html><html lang=\"") + (german ? "de" : "en")
        + QStringLiteral("\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
          "<title>") + title + QStringLiteral("</title><style>"
          "body{margin:0;background:#101114;color:#e8e9ec;font:16px system-ui,sans-serif;display:flex;justify-content:center}"
          "main{width:100%;max-width:420px;padding:24px 18px}h1{font-size:20px;margin:0 0 4px}"
          "p{color:#9aa0a8;margin:0 0 20px}label{display:block;font-size:13px;color:#9aa0a8;margin:14px 0 6px}"
          "input{width:100%;box-sizing:border-box;padding:12px;font-size:16px;color:#fff;background:#1b1d22;border:1px solid #333840;border-radius:8px}"
          "button{margin-top:20px;width:100%;padding:13px;font-size:16px;font-weight:600;color:#101114;background:#ffb43a;border:0;border-radius:8px}"
          ".m{padding:10px 12px;border-radius:8px;background:#1b1d22;margin-bottom:16px}"
          "</style></head><body><main><h1>") + title + QStringLiteral("</h1><p>") + heading + QStringLiteral("</p>");
    if (!message.isEmpty())
        html += QStringLiteral("<div class=\"m\">") + escapeHtml(message) + QStringLiteral("</div>");
    if (m_closed.isEmpty()) {
        html += QStringLiteral("<form method=\"post\" action=\"/request\" autocomplete=\"off\"><label for=\"t\">") + songLabel
            + QStringLiteral("</label><input id=\"t\" name=\"text\" maxlength=\"120\" required><label for=\"n\">") + nameLabel
            + QStringLiteral("</label><input id=\"n\" name=\"name\" maxlength=\"24\"><button type=\"submit\">") + send
            + QStringLiteral("</button></form>");
    }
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
        return {200, "text/html; charset=utf-8", page(message, german), {}};
    }
    if (path == "/request") {
        if (method != "POST")
            return {405, "text/plain; charset=utf-8", "Method not allowed", {}};
        if (!m_closed.isEmpty() || body.size() > kMaxBody)
            return {303, {}, {}, "/?bad=1"};
        const qint64 now = m_now();
        if (m_lastByClient.value(client, -kMinIntervalMs) + kMinIntervalMs > now)
            return {303, {}, {}, "/?wait=1"};
        const auto form = parseForm(body);
        const QString text = form.value(QStringLiteral("text")).trimmed();
        if (text.size() < 2)
            return {303, {}, {}, "/?bad=1"};
        if (m_lastByClient.size() > 2048)
            m_lastByClient.clear();
        m_lastByClient.insert(client, now);
        if (m_sink)
            m_sink(text, form.value(QStringLiteral("name")), client);
        return {303, {}, {}, "/?ok=1"};
    }
    return {404, "text/plain; charset=utf-8", "Not found", {}};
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
