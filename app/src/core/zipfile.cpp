#include "zipfile.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

#include <array>

namespace lt {

namespace {

quint32 le(const QByteArray& d, qsizetype i, int n) {
    quint32 v = 0;
    for (int k = n - 1; k >= 0; --k) v = v << 8 | uchar(d[i + k]);
    return v;
}

quint32 crc32(const QByteArray& d) {
    static const auto table = [] {
        std::array<quint32, 256> t{};
        for (quint32 i = 0; i < 256; ++i) {
            quint32 c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    quint32 c = 0xFFFFFFFFu;
    for (const char ch : d) c = table[(c ^ uchar(ch)) & 0xFF] ^ (c >> 8);
    return ~c;
}

struct Bits {
    const QByteArray& d;
    qsizetype pos = 0;
    quint32 buf = 0;
    int n = 0;
    bool bad = false;
    int take(int count) {
        while (n < count) {
            if (pos >= d.size()) {
                bad = true;
                return 0;
            }
            buf |= quint32(uchar(d[pos++])) << n;
            n += 8;
        }
        const int v = int(buf & ((1u << count) - 1));
        buf >>= count;
        n -= count;
        return v;
    }
};

// A canonical Huffman code: how many codes of each length, and the symbols in code order.
struct Huffman {
    std::array<int, 16> count{};
    std::array<int, 288> symbol{};
    void build(const int* lengths, int n) {
        count.fill(0);
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        count[0] = 0;
        std::array<int, 16> at{};
        for (int l = 1; l < 15; ++l) at[l + 1] = at[l] + count[l];
        for (int i = 0; i < n; ++i)
            if (lengths[i]) symbol[at[lengths[i]]++] = i;
    }
    int decode(Bits& b) const {
        int code = 0, first = 0, index = 0;
        for (int l = 1; l <= 15; ++l) {
            code |= b.take(1);
            if (b.bad) return -1;
            if (code - count[l] < first) return symbol[index + (code - first)];
            index += count[l];
            first = (first + count[l]) << 1;
            code <<= 1;
        }
        b.bad = true;
        return -1;
    }
};

bool codes(Bits& b, const Huffman& lit, const Huffman& dist, qsizetype size, QByteArray* out) {
    static const int lbase[] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const int lext[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const int dbase[] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const int dext[] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    for (;;) {
        int s = lit.decode(b);
        if (s < 0) return false;
        if (s == 256) return true;
        if (s < 256) {
            if (out->size() >= size) return false;
            out->append(char(s));
            continue;
        }
        s -= 257;
        if (s >= 29) return false;
        const int len = lbase[s] + b.take(lext[s]);
        const int ds = dist.decode(b);
        if (ds < 0 || ds >= 30) return false;
        const qsizetype back = dbase[ds] + b.take(dext[ds]);
        if (b.bad || back > out->size() || out->size() + len > size) return false;
        for (int k = 0; k < len; ++k) out->append(out->at(out->size() - back));
    }
}

}  // namespace

bool inflateRaw(const QByteArray& in, qsizetype size, QByteArray* out) {
    Bits b{in};
    out->clear();
    out->reserve(std::min(size, in.size() * 8));   // the stated size may be a lie: grown as the data come
    for (bool last = false; !last;) {
        last = b.take(1);
        const int type = b.take(2);
        if (b.bad || type == 3) return false;
        if (type == 0) {
            b.buf = 0;
            b.n = 0;
            if (b.pos + 4 > in.size()) return false;
            const qsizetype len = le(in, b.pos, 2);
            if (len != qsizetype(~le(in, b.pos + 2, 2) & 0xFFFF) || b.pos + 4 + len > in.size() || out->size() + len > size) return false;
            out->append(in.constData() + b.pos + 4, len);
            b.pos += 4 + len;
            continue;
        }
        Huffman lit, dist;
        int l[320] = {0};
        if (type == 1) {
            for (int i = 0; i < 288; ++i) l[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            lit.build(l, 288);
            for (int i = 0; i < 30; ++i) l[i] = 5;
            dist.build(l, 30);
        } else {
            static const int order[] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            const int nl = b.take(5) + 257, nd = b.take(5) + 1, nc = b.take(4) + 4;
            if (b.bad || nl > 286 || nd > 30) return false;
            for (int i = 0; i < nc; ++i) l[order[i]] = b.take(3);
            Huffman lengths;
            lengths.build(l, 19);
            for (int& v : l) v = 0;
            for (int i = 0; i < nl + nd;) {
                const int s = lengths.decode(b);
                if (s < 0) return false;
                if (s < 16) {
                    l[i++] = s;
                    continue;
                }
                if (s == 16 && i == 0) return false;
                const int v = s == 16 ? l[i - 1] : 0, n = s == 16 ? 3 + b.take(2) : s == 17 ? 3 + b.take(3) : 11 + b.take(7);
                if (b.bad || i + n > nl + nd) return false;
                for (int k = 0; k < n; ++k) l[i++] = v;
            }
            lit.build(l, nl);
            dist.build(l + nl, nd);
        }
        if (!codes(b, lit, dist, size, out)) return false;
    }
    return out->size() == size;
}

bool unzip(const QString& zip, const QString& folder, QString* error) {
    const QString name = QFileInfo(zip).fileName();
    const auto fail = [&](const QString& why) {
        if (error) *error = QStringLiteral("%1 %2").arg(name, why);
        return false;
    };
    QFile f(zip);
    if (!f.open(QIODevice::ReadOnly)) return fail(QStringLiteral("cannot be read"));
    const QByteArray d = f.readAll();
    const qsizetype e = d.lastIndexOf(QByteArray("PK\5\6", 4));
    if (e < 0 || e + 22 > d.size()) return fail(QStringLiteral("is not a complete ZIP file"));
    const int n = int(le(d, e + 10, 2));
    qsizetype c = le(d, e + 16, 4);
    if (n == 0xFFFF || c == 0xFFFFFFFFll) return fail(QStringLiteral("is too large to be opened here: unzip it and open the folder"));
    if (!QDir().mkpath(folder)) return fail(QStringLiteral("cannot be unpacked into %1").arg(folder));
    for (int i = 0; i < n; ++i) {
        if (c + 46 > d.size() || le(d, c, 4) != 0x02014b50) return fail(QStringLiteral("is damaged"));
        const int flags = int(le(d, c + 8, 2)), method = int(le(d, c + 10, 2)), nameLen = int(le(d, c + 28, 2));
        const quint32 crc = le(d, c + 16, 4);
        const qsizetype packed = le(d, c + 20, 4), size = le(d, c + 24, 4), local = le(d, c + 42, 4);
        if (c + 46 + nameLen > d.size()) return fail(QStringLiteral("is damaged"));
        const QString member = QString::fromUtf8(d.mid(c + 46, nameLen)).replace(QLatin1Char('\\'), QLatin1Char('/'));
        c += 46 + nameLen + le(d, c + 30, 2) + le(d, c + 32, 2);
        const QString clean = QDir::cleanPath(member);
        if (clean.startsWith(QLatin1Char('/')) || clean == QLatin1String("..") || clean.startsWith(QLatin1String("../")) || clean.contains(QLatin1Char(':')))
            return fail(QStringLiteral("holds a file name that leads outside its folder"));
        const QString target = folder + QLatin1Char('/') + clean;
        if (member.endsWith(QLatin1Char('/'))) {
            QDir().mkpath(target);
            continue;
        }
        if (flags & 1) return fail(QStringLiteral("is protected with a password: unzip it and open the folder"));
        if (local + 30 > d.size() || le(d, local, 4) != 0x04034b50) return fail(QStringLiteral("is damaged"));
        const qsizetype at = local + 30 + le(d, local + 26, 2) + le(d, local + 28, 2);
        if (at + packed > d.size()) return fail(QStringLiteral("is damaged"));
        QByteArray bytes = d.mid(at, packed);
        if (method == 8) {
            QByteArray plain;
            if (!inflateRaw(bytes, size, &plain)) return fail(QStringLiteral("is damaged (%1)").arg(member));
            bytes = plain;
        } else if (method != 0) {
            return fail(QStringLiteral("is packed in a way that is not known here: unzip it and open the folder"));
        }
        if (bytes.size() != size || crc32(bytes) != crc) return fail(QStringLiteral("is damaged (%1)").arg(member));
        QDir().mkpath(QFileInfo(target).absolutePath());
        QFile t(target);
        if (!t.open(QIODevice::WriteOnly) || t.write(bytes) != bytes.size() || !t.flush()) return fail(QStringLiteral("cannot be unpacked into %1").arg(folder));
    }
    return true;
}

QString openZip(const QString& zip, const QString& workspace, QString* error) {
    QFile f(zip);
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!f.open(QIODevice::ReadOnly) || !hash.addData(&f)) {
        if (error) *error = QStringLiteral("%1 cannot be read").arg(QFileInfo(zip).fileName());
        return {};
    }
    const QByteArray sum = hash.result().toHex();
    const QString base = workspace + QLatin1Char('/') + QFileInfo(zip).completeBaseName(), mark = QStringLiteral("/.unpacked-from");
    QString folder = base;
    bool there = false;
    for (int k = 2; QFileInfo::exists(folder); ++k) {
        QFile m(folder + mark);
        if ((there = m.open(QIODevice::ReadOnly) && m.readAll() == sum)) break;
        folder = base + QStringLiteral("-%1").arg(k);
    }
    if (!there) {
        const QString part = folder + QStringLiteral(".part");
        QDir(part).removeRecursively();
        if (!unzip(zip, part, error)) {
            QDir(part).removeRecursively();
            return {};
        }
        QFile m(part + mark);
        if (!m.open(QIODevice::WriteOnly) || m.write(sum) != sum.size() || (m.close(), !QDir().rename(part, folder))) {
            QDir(part).removeRecursively();
            if (error) *error = QStringLiteral("%1 cannot be unpacked into %2").arg(QFileInfo(zip).fileName(), folder);
            return {};
        }
    }
    QStringList projects, sessions;
    QDirIterator it(folder, {QStringLiteral("project.json"), QStringLiteral("session.json")}, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        it.next();
        (it.fileName() == QLatin1String("project.json") ? projects : sessions) << it.fileInfo().absolutePath();
    }
    if (projects.size() == 1) return projects.first();
    if (projects.isEmpty() && sessions.size() == 1) return sessions.first();
    if (error)
        *error = projects.isEmpty() && sessions.isEmpty() ? QStringLiteral("%1 holds no recording").arg(QFileInfo(zip).fileName())
                                                          : QStringLiteral("%1 holds several recordings: open one of the folders in %2").arg(QFileInfo(zip).fileName(), folder);
    return {};
}

}  // namespace lt
