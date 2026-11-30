#include "util.h"

#include <QDateTime>
#include <QDir>
#include <QJsonDocument>
#include <QSettings>

#include <bitset>
#include <chrono>
#include <cmath>

namespace lt {

double wallNow() {
    using namespace std::chrono;
    return duration_cast<microseconds>(system_clock::now().time_since_epoch()).count() * 1e-6;
}

QString textView(const QByteArray& b, int maxBytes) {
    QString out;
    const int n = maxBytes < 0 ? int(b.size()) : std::min(int(b.size()), maxBytes);
    out.reserve(n * 2);
    for (int i = 0; i < n; ++i) {
        const unsigned char x = static_cast<unsigned char>(b[i]);
        if (x == 13) out += QLatin1String("\\r");
        else if (x == 10) out += QLatin1String("\\n");
        else if (x == 9) out += QLatin1String("\\t");
        else if (x == 92) out += QLatin1String("\\\\");
        else if (x >= 32 && x < 127) out += QChar(x);
        else out += QStringLiteral("\\x%1").arg(x, 2, 16, QLatin1Char('0'));
    }
    if (n < b.size()) out += QStringLiteral("…");
    return out;
}

QString hexView(const QByteArray& b, int maxBytes) {
    const QByteArray part = maxBytes < 0 ? b : b.left(maxBytes);
    QString s = QString::fromLatin1(part.toHex(' '));
    if (part.size() < b.size()) s += QStringLiteral(" …");
    return s;
}

static QDateTime toDateTime(double t) {
    return QDateTime::fromMSecsSinceEpoch(qint64(std::llround(t * 1000.0)));
}

QString isoLocal(double t) { return toDateTime(t).toOffsetFromUtc(toDateTime(t).offsetFromUtc()).toString(Qt::ISODateWithMs); }

QString stampName(double t) { return toDateTime(t).toString(QStringLiteral("yyyyMMdd-HHmmss")); }

QString clockText(double s, bool millis) {
    const bool neg = s < 0;
    s = std::fabs(s);
    const qint64 ms = qint64(std::llround(s * 1000));
    const qint64 h = ms / 3600000, m = ms / 60000 % 60, sec = ms / 1000 % 60, f = ms % 1000;
    QString out = h ? QStringLiteral("%1:%2:%3").arg(h).arg(m, 2, 10, QLatin1Char('0')).arg(sec, 2, 10, QLatin1Char('0'))
                    : QStringLiteral("%1:%2").arg(m).arg(sec, 2, 10, QLatin1Char('0'));
    if (millis) out += QStringLiteral(".%1").arg(f, 3, 10, QLatin1Char('0'));
    return neg ? QLatin1Char('-') + out : out;
}

QByteArray eventLine(double t, const QString& kind, const QJsonObject& fields) {
    QByteArray line = "{\"t\":" + QByteArray::number(t, 'f', 6) + ",\"kind\":" +
                      QJsonDocument(QJsonObject{{QStringLiteral("k"), kind}}).toJson(QJsonDocument::Compact).mid(5).chopped(1);
    QJsonObject rest = fields;
    rest.remove(QStringLiteral("t"));
    rest.remove(QStringLiteral("kind"));
    if (!rest.isEmpty()) line += ',' + QJsonDocument(rest).toJson(QJsonDocument::Compact).mid(1).chopped(1);
    return line + "}\n";
}

QString workspaceDir() {
    const QString env = qEnvironmentVariable("LIBRETAP_HOME");
    if (!env.isEmpty()) return env;
    const QString chosen = QSettings(QStringLiteral("LibreTap"), QStringLiteral("LibreTap")).value(QStringLiteral("workspace")).toString();
    if (!chosen.isEmpty()) return chosen;
    return QDir::home().filePath(QStringLiteral("LibreTap"));
}

QString recorderName() { return QStringLiteral("LibreTap " LIBRETAP_VERSION); }

namespace {
bool textByte(unsigned x) { return (x >= 32 && x < 127) || x == 9 || x == 10 || x == 13 || (x >= 2 && x <= 6) || x == 0x15; }
bool glitchByte(unsigned x) {
    return x == 0 || x == 0xFF || x == 0xFE || x == 0xFC || x == 0xF8 || x == 0xF0 || x == 0xE0 || x == 0xC0 || x == 0x80;
}
}  // namespace

ByteLook lookAt(const QByteArray& b) {
    ByteLook l;
    l.bytes = b.size();
    if (b.isEmpty()) return l;
    qint64 count[256] = {};
    qint64 text = 0, glitch = 0, text7 = 0, high = 0, odd = 0;
    for (char c : b) {
        const unsigned x = static_cast<unsigned char>(c);
        ++count[x];
        text += textByte(x);
        glitch += glitchByte(x);
        text7 += textByte(x & 0x7F) || (x & 0x7F) == 0;   // NUL is a normal framing byte in 7-bit protocols
        high += (x & 0x80) != 0;
        odd += std::bitset<8>(x).count() & 1;
    }
    static const auto runShaped = [](unsigned x) {
        // one transition at most when the byte is read LSB first: 0x00 0x80 0xC0 ... 0xFF and 0x01 0x03 ... 0x7F
        const unsigned y = x ^ (x >> 1);
        return std::bitset<8>(y & 0x7F).count() <= 1;
    };
    qint64 edgy = 0;
    for (char c : b) edgy += runShaped(static_cast<unsigned char>(c));
    const double n = double(b.size());
    l.edgy = edgy / n;
    l.text = text / n;
    l.glitch = glitch / n;
    l.text7 = text7 / n;
    qint64 most = 0;
    for (int v = 0; v < 256; ++v) {
        l.distinct += count[v] > 0;
        if (count[v] > most) most = count[v], l.common = v;
    }
    // 7 data bits + a parity bit read as 8N1: the 8th bit is set on a good share of the bytes and always makes the
    // number of ones odd (7O1) or even (7E1). Plain 8-bit ASCII has the 8th bit clear: no parity seen.
    if (b.size() >= 16 && high >= n * 0.1 && l.text7 >= 0.9) {
        if (odd >= n * 0.97) l.parity = 'O';
        else if (n - odd >= n * 0.97) l.parity = 'E';
    }
    return l;
}

bool ByteLook::oversampled() const {
    // Two to four run-shaped values and nothing else: a UART reading a slower line sees each real bit several
    // times, so every byte is one run of 0s followed by 1s. Pickup on a floating input is not that tidy.
    return bytes >= 16 && distinct >= 2 && distinct <= 4 && edgy >= 0.98;
}

bool ByteLook::noise() const {
    if (oversampled()) return false;   // a live line at the wrong rate, not a dead one
    return bytes >= 8 && ((glitch >= 0.85 && distinct <= 12) || glitch >= 0.97);
}

double ByteLook::score() const { return noise() ? 0 : parity ? text7 : text; }

QString ByteLook::format() const { return parity ? QStringLiteral("7%1%2").arg(QLatin1Char(parity)).arg(1) : QStringLiteral("8N1"); }

QString ByteLook::describe() const {
    if (!bytes) return QStringLiteral("no bytes");
    if (oversampled())
        return QStringLiteral("%1 bytes, only %2 run-shaped values (mostly 0x%3): a live line read far too fast")
            .arg(bytes).arg(distinct).arg(common, 2, 16, QLatin1Char('0'));
    const QString hex = QStringLiteral("0x%1").arg(common, 2, 16, QLatin1Char('0')).toUpper().replace(QStringLiteral("0X"), QStringLiteral("0x"));
    if (distinct == 1) return QStringLiteral("%1 bytes, all %2").arg(bytes).arg(hex);
    if (glitch >= 1) return QStringLiteral("%1 bytes, all 0x00/0xFF-like (mostly %2)").arg(bytes).arg(hex);
    return QStringLiteral("%1 bytes, %2 % of them 0x00/0xFF-like (mostly %3)").arg(bytes).arg(int(glitch * 100)).arg(hex);
}

QString noiseSentence(const QString& line, const ByteLook& l) {
    return QStringLiteral("%1: %2: a floating input or electrical pickup, not traffic. Check that the lead is connected, and "
                          "that these pins of this port really carry RS-232 (a quiet RS-232 line that is wired right gives "
                          "0 bytes). `LibreTapCLI guess` while the vendor software talks tells you more.")
        .arg(line, l.describe());
}

}  // namespace lt
