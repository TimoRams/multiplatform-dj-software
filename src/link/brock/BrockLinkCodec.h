#pragma once

#include <QByteArray>
#include <QString>
#include <QUuid>

#include <cstdint>
#include <cstring>

// Minimal big-endian binary writer/reader for the BROCKDJ Link wire format.
// Deliberately independent of QDataStream so that other implementations can
// follow docs/brockdj-link-protocol.md byte for byte.
namespace brocklink {

class Writer {
public:
    Writer& u8(quint8 v) { m_buf.append(static_cast<char>(v)); return *this; }
    Writer& i8(qint8 v) { return u8(static_cast<quint8>(v)); }
    Writer& u16(quint16 v) { return be(v, 2); }
    Writer& u32(quint32 v) { return be(v, 4); }
    Writer& u64(quint64 v) { return be(v, 8); }
    Writer& i32(qint32 v) { return u32(static_cast<quint32>(v)); }
    Writer& i64(qint64 v) { return u64(static_cast<quint64>(v)); }
    Writer& f32(float v) { quint32 bits; std::memcpy(&bits, &v, 4); return u32(bits); }
    Writer& f64(double v) { quint64 bits; std::memcpy(&bits, &v, 8); return u64(bits); }
    Writer& boolean(bool v) { return u8(v ? 1 : 0); }
    Writer& uuid(const QUuid& v) { m_buf.append(v.toRfc4122()); return *this; }
    Writer& bytes(const QByteArray& v) { m_buf.append(v); return *this; }
    // UTF-8, u16 length prefix, at most `maxBytes` (cut on a character boundary).
    Writer& string(const QString& v, int maxBytes = 1000)
    {
        QByteArray utf8 = v.toUtf8();
        if (utf8.size() > maxBytes) {
            utf8.truncate(maxBytes);
            while (!utf8.isEmpty() && (static_cast<quint8>(utf8.back()) & 0xC0) == 0x80)
                utf8.chop(1);
            if (!utf8.isEmpty() && static_cast<quint8>(utf8.back()) >= 0xC0)
                utf8.chop(1);
        }
        u16(static_cast<quint16>(utf8.size()));
        m_buf.append(utf8);
        return *this;
    }
    [[nodiscard]] QByteArray take() { return std::move(m_buf); }
    [[nodiscard]] const QByteArray& data() const { return m_buf; }

private:
    Writer& be(quint64 v, int n)
    {
        for (int i = n - 1; i >= 0; --i)
            m_buf.append(static_cast<char>((v >> (8 * i)) & 0xff));
        return *this;
    }
    QByteArray m_buf;
};

class Reader {
public:
    explicit Reader(const QByteArray& data) : m_data(data) {}
    [[nodiscard]] bool ok() const { return m_ok; }
    [[nodiscard]] bool atEnd() const { return m_pos == m_data.size(); }
    [[nodiscard]] int remaining() const { return static_cast<int>(m_data.size() - m_pos); }

    quint8 u8() { return static_cast<quint8>(be(1)); }
    qint8 i8() { return static_cast<qint8>(u8()); }
    quint16 u16() { return static_cast<quint16>(be(2)); }
    quint32 u32() { return static_cast<quint32>(be(4)); }
    quint64 u64() { return be(8); }
    qint32 i32() { return static_cast<qint32>(u32()); }
    qint64 i64() { return static_cast<qint64>(u64()); }
    float f32() { const quint32 bits = u32(); float v; std::memcpy(&v, &bits, 4); return v; }
    double f64() { const quint64 bits = u64(); double v; std::memcpy(&v, &bits, 8); return v; }
    bool boolean() { return u8() != 0; }
    QUuid uuid() { return QUuid::fromRfc4122(take(16)); }
    QByteArray take(int n)
    {
        if (!m_ok || n < 0 || m_pos + n > m_data.size()) {
            m_ok = false;
            return QByteArray(static_cast<qsizetype>(n < 0 ? 0 : n), '\0');
        }
        const QByteArray out = m_data.mid(m_pos, n);
        m_pos += n;
        return out;
    }
    QString string()
    {
        const int n = u16();
        return QString::fromUtf8(take(n));
    }

private:
    quint64 be(int n)
    {
        if (!m_ok || m_pos + n > m_data.size()) {
            m_ok = false;
            return 0;
        }
        quint64 v = 0;
        for (int i = 0; i < n; ++i)
            v = (v << 8) | static_cast<quint8>(m_data[m_pos + i]);
        m_pos += n;
        return v;
    }
    QByteArray m_data;
    qsizetype m_pos = 0;
    bool m_ok = true;
};

} // namespace brocklink
