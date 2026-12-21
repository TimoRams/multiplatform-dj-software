#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QMessageAuthenticationCode>
#include <QPasswordDigestor>
#include <QRandomGenerator>
#include <QString>
#include <QUuid>

#include <array>
#include <optional>

#include "link/brock/BrockLinkCodec.h"

// Group authentication for BROCKDJ Link.
//
// All instances that know the same pairing code share one group key. Every
// datagram is wrapped in an envelope that carries an HMAC-SHA256 tag; frames
// that do not verify are dropped, so only paired computers can be seen,
// controlled or loaded onto. The envelope also carries a per-sender counter
// that receivers check in a sliding window (replay protection).
//
// This authenticates; it does not encrypt. Track titles and positions are
// visible to anyone on the network, but nobody can forge or replay commands.
namespace brocklink {

inline constexpr quint32 kEnvelopeMagic = 0x42524C4B; // "BRLK"
inline constexpr quint8 kEnvelopeVersion = 2;
inline constexpr int kTagSize = 32;
inline constexpr int kGroupIdSize = 8;

class GroupKey {
public:
    // 32 symbols, no 0/O/1/I: easy to read aloud and to type. 16 symbols = 80 bits.
    static constexpr const char* kAlphabet = "ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
    static constexpr int kCodeLength = 16;

    GroupKey() = default;

    static GroupKey generate()
    {
        QString code;
        for (int i = 0; i < kCodeLength; ++i)
            code += QLatin1Char(kAlphabet[QRandomGenerator::system()->bounded(32)]);
        return fromCode(code);
    }

    // Accepts "ABCD-EFGH-...", lower case and spaces. Returns an invalid key otherwise.
    static GroupKey fromCode(const QString& input)
    {
        QString code;
        for (const QChar c : input) {
            if (c == QLatin1Char('-') || c.isSpace())
                continue;
            code += c.toUpper();
        }
        if (code.size() != kCodeLength)
            return {};
        for (const QChar c : code)
            if (!QLatin1String(kAlphabet).contains(c))
                return {};
        GroupKey key;
        key.m_code = code;
        key.m_key = QPasswordDigestor::deriveKeyPbkdf2(
            QCryptographicHash::Sha256, code.toLatin1(), QByteArrayLiteral("BROCKDJ-LINK/v2"), 20000, 32);
        key.m_id = QCryptographicHash::hash(QByteArrayLiteral("BROCKDJ-LINK/id") + key.m_key,
                                            QCryptographicHash::Sha256).left(kGroupIdSize);
        return key;
    }

    [[nodiscard]] bool valid() const { return !m_key.isEmpty(); }
    [[nodiscard]] const QByteArray& key() const { return m_key; }
    [[nodiscard]] const QByteArray& id() const { return m_id; }
    // "ABCD-EFGH-JKLM-NPQR"
    [[nodiscard]] QString displayCode() const
    {
        QStringList parts;
        for (int i = 0; i < m_code.size(); i += 4)
            parts << m_code.mid(i, 4);
        return parts.join(QLatin1Char('-'));
    }
    // Short public identifier to compare groups by eye (not secret).
    [[nodiscard]] QString fingerprint() const { return QString::fromLatin1(m_id.left(3).toHex().toUpper()); }

private:
    QString m_code;
    QByteArray m_key;
    QByteArray m_id;
};

// magic u32 | version u8 | group id [8] | sender uuid [16] | counter u64 |
// payload length u16 | payload | HMAC-SHA256 tag [32] over everything before it.
inline QByteArray seal(const GroupKey& key, const QUuid& sender, quint64 counter, const QByteArray& payload)
{
    Writer w;
    w.u32(kEnvelopeMagic).u8(kEnvelopeVersion).bytes(key.id()).uuid(sender).u64(counter)
        .u16(static_cast<quint16>(payload.size())).bytes(payload);
    QByteArray frame = w.take();
    frame.append(QMessageAuthenticationCode::hash(frame, key.key(), QCryptographicHash::Sha256));
    return frame;
}

struct Opened {
    QUuid sender;
    quint64 counter = 0;
    QByteArray payload;
};

inline std::optional<Opened> open(const GroupKey& key, const QByteArray& datagram)
{
    constexpr int kHeader = 4 + 1 + kGroupIdSize + 16 + 8 + 2;
    if (!key.valid() || datagram.size() < kHeader + kTagSize)
        return std::nullopt;
    Reader r(datagram);
    if (r.u32() != kEnvelopeMagic || r.u8() != kEnvelopeVersion)
        return std::nullopt;
    if (r.take(kGroupIdSize) != key.id())
        return std::nullopt;
    Opened out;
    out.sender = r.uuid();
    out.counter = r.u64();
    const int length = r.u16();
    if (datagram.size() != kHeader + length + kTagSize)
        return std::nullopt;
    const QByteArray body = datagram.left(kHeader + length);
    const QByteArray expected = QMessageAuthenticationCode::hash(body, key.key(), QCryptographicHash::Sha256);
    const QByteArray tag = datagram.right(kTagSize);
    // Constant-time comparison.
    unsigned diff = 0;
    for (int i = 0; i < kTagSize; ++i)
        diff |= static_cast<unsigned char>(expected[i]) ^ static_cast<unsigned char>(tag[i]);
    if (diff != 0 || out.sender.isNull())
        return std::nullopt;
    out.payload = datagram.mid(kHeader, length);
    return out;
}

// Sliding window of the last 128 counters of one sender. Rejects duplicates
// (multicast can deliver a datagram once per network interface) and replays.
class ReplayWindow {
public:
    bool accept(quint64 counter)
    {
        if (!m_started) {
            m_started = true;
            m_highest = counter;
            m_bits[0] = 1;
            m_bits[1] = 0;
            return true;
        }
        if (counter > m_highest) {
            const quint64 shift = counter - m_highest;
            if (shift >= 128) {
                m_bits[0] = 1;
                m_bits[1] = 0;
            } else if (shift >= 64) {
                m_bits[1] = m_bits[0] << (shift - 64);
                m_bits[0] = 1;
            } else {
                m_bits[1] = (m_bits[1] << shift) | (m_bits[0] >> (64 - shift));
                m_bits[0] = (m_bits[0] << shift) | 1;
            }
            m_highest = counter;
            return true;
        }
        const quint64 behind = m_highest - counter;
        if (behind >= 128)
            return false;
        quint64& word = m_bits[behind / 64];
        const quint64 bit = quint64(1) << (behind % 64);
        if (word & bit)
            return false;
        word |= bit;
        return true;
    }

private:
    bool m_started = false;
    quint64 m_highest = 0;
    std::array<quint64, 2> m_bits{};
};

} // namespace brocklink
