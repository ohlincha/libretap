// A Tick session with a USB recording beside it (usb.pcap, USBPcap), from the synthetic session of
// tests/scripts/make_usb_session.py: every byte, every time, one order with clicks and pictures; a recording that is
// cut off, empty, damaged or missing leaves the rest of the session as it is. The session comes as a ZIP.
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <functional>

#include "core/analysis.h"
#include "core/project.h"
#include "core/timeline.h"
#include "core/zipfile.h"

using namespace lt;

namespace {
const QString kZip = QStringLiteral(TEST_DATA "/usb-session.zip");
constexpr double kT0 = 1767225600.0;

struct Want {
    double t;
    QString kind;
    int ep, role;
    QByteArray bytes;
};

QByteArray answer(int i) {
    QByteArray b;
    for (int k = 0; k < 256; ++k) b += char((k * 7 + i) % 256);
    return b;
}

std::vector<Want> wanted() {
    std::vector<Want> w{{kT0 + 0.5, QStringLiteral("usb"), 0, 1, {}}};   // the descriptor, told in words
    for (int i = 0; i < 50; ++i) {
        const double t = kT0 + 1 + 0.1 * i;
        w.push_back({t, QStringLiteral("data"), 2, 0, QStringLiteral("CMD%1").arg(i, 5, 10, QLatin1Char('0')).toLatin1()});
        if (i % 10 == 0) w.push_back({t + 0.002, QStringLiteral("usb"), 0, 0, QByteArray(1, char(0xA5)) + char(i)});
        w.push_back({t + 0.004, QStringLiteral("data"), 1, 1, answer(i)});
        w.push_back({t + 0.006, QStringLiteral("data"), 3, 1, QByteArray(1, char(i)) + char(255 - i) + '\0'});
        if (i % 10 == 0) w.push_back({t + 0.0075, QStringLiteral("input"), -1, -1, {}});
        if (i % 25 == 0) w.push_back({t + 0.008, QStringLiteral("frame"), -1, -1, {}});
    }
    return w;
}

int usbCount(const Session& s) {
    return int(std::count_if(s.events.begin(), s.events.end(), [](const Event& e) { return e.src == QLatin1String("usb"); }));
}
}  // namespace

class TestTickUsb : public QObject {
    Q_OBJECT
    QTemporaryDir dir_;
    int n_ = 0;
    QString unpacked() {   // a fresh copy of the session
        const QString d = dir_.filePath(QStringLiteral("s%1").arg(++n_));
        QString err;
        if (!unzip(kZip, d, &err)) qWarning("%s", qPrintable(err));
        return d + QStringLiteral("/20260101-000000-TESTPC");
    }
    // the session with its usb.pcap changed (remove: no file): the note and the USB events left; the rest must be there
    void changed(const std::function<void(QByteArray&)>& change, bool remove, const QString& note, int usbEvents) {
        const QString s = unpacked(), file = s + QStringLiteral("/usb.pcap");
        QFile f(file);
        QVERIFY(f.open(QIODevice::ReadOnly));
        QByteArray b = f.readAll();
        f.close();
        QVERIFY(QFile::remove(file));
        if (!remove) {
            change(b);
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
            f.close();
        }
        Project p;
        QString err;
        QVERIFY2(Project::load(s, &p, &err), qPrintable(err));
        const Session& ss = p.sessions[0].session;
        QCOMPARE(ss.notes, QStringList{QStringLiteral("The USB recording (usb.pcap) ") + note});
        QCOMPARE(usbCount(ss), usbEvents);
        QCOMPARE(ss.count(QStringLiteral("input")), 5);
        QCOMPARE(ss.count(QStringLiteral("frame")), 2);
    }

private slots:
    // Tick's second offset: a drift is spread over the recording; a clock that was set, or no end, leaves the first one
    void clockDrift() {
        const double t0 = 1767225600;
        struct Case { double end; bool ended; double drift; };
        for (const Case& c : {Case{0.5, true, 0.5}, Case{-0.5, true, -0.5}, Case{60, true, 0}, Case{-3000, true, 0}, Case{0.5, false, 0}}) {
            const QString d = unpacked();
            QFile f(d + QStringLiteral("/session.json"));
            QVERIFY(f.open(QIODevice::ReadOnly));
            QByteArray b = f.readAll();
            f.close();
            QVERIFY(b.contains("\"pcap_offset_us\": 1234567"));
            b.replace("\"pcap_offset_us\": 1234567", "\"pcap_offset_us\": 1234567, \"pcap_offset_end_us\": " + QByteArray::number(qint64(1234567 + c.end * 1e6)));
            if (c.ended) b.replace("\"version\": 1,", "\"version\": 1, \"ended\": \"2026-01-01T00:00:10.000+00:00\",");
            QVERIFY(QFile::remove(f.fileName()));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(b) == b.size());
            f.close();
            Session s;
            QString err;
            QVERIFY2(Session::load(d, &s, &err), qPrintable(err));
            std::vector<double> got, want;
            for (const Event& e : s.events) if (e.src == QLatin1String("usb")) got.push_back(e.t - t0);
            for (const Want& w : wanted()) if (w.ep >= 0) want.push_back((w.t - t0) * (1 + c.drift / (10 - c.drift)));
            QCOMPARE(got.size(), want.size());
            for (size_t i = 0; i < got.size(); ++i)
                QVERIFY2(std::abs(got[i] - want[i]) < 0.0005, qPrintable(QStringLiteral("end %1, event %2: %3").arg(c.end).arg(i).arg(got[i] - want[i])));
        }
    }
    void everyByteAndTime() {
        Session s;
        QString err;
        QVERIFY2(Session::load(unpacked(), &s, &err), qPrintable(err));
        QVERIFY2(s.notes.isEmpty(), qPrintable(s.notes.join(QLatin1Char('\n'))));
        const std::vector<Want> w = wanted();
        QCOMPARE(s.events.size(), w.size());
        for (size_t i = 0; i < w.size(); ++i) {
            const Event& e = s.events[i];
            QCOMPARE(e.kind, w[i].kind);
            QVERIFY2(std::abs(e.t - w[i].t) < 0.0005, qPrintable(QStringLiteral("event %1: %2").arg(i).arg(e.t - w[i].t)));
            if (w[i].ep < 0) continue;
            QCOMPARE(e.o.value(QStringLiteral("ep")).toInt(), w[i].ep);
            QCOMPARE(s.role(e), w[i].role);
            QCOMPARE(e.bytes(), w[i].bytes);
            QCOMPARE(e.str("dev"), QStringLiteral("1234:5678"));
        }
    }

    void words() {
        Project p;
        QVERIFY(Project::load(unpacked(), &p, nullptr));
        Timeline tl;
        tl.build(p);
        QStringList who;
        for (const TItem& it : tl.rows) who << describe(p, it).who;
        QVERIFY2(who.contains(QStringLiteral("PC → Lab Instrument (USB ep 2)")), qPrintable(who.join(QLatin1Char('\n'))));
        QVERIFY(who.contains(QStringLiteral("Lab Instrument → PC (USB ep 1)")));
        QVERIFY(who.contains(QStringLiteral("Lab Instrument → PC (USB ep 3)")));
        QVERIFY(who.contains(QStringLiteral("USB control (Lab Instrument)")));
        QCOMPARE(p.sessions[0].session.source(QStringLiteral("usb")).value(QStringLiteral("label")).toString(), QStringLiteral("Lab Instrument (USB 1234:5678)"));
        QVERIFY(!messages(p, tl, nullptr).empty());
    }

    void soundIsNamed() {   // isochronous transfers are left out, and that is said
        Session whole;
        QVERIFY(Session::load(unpacked(), &whole, nullptr));
        changed([](QByteArray& b) {
            const QByteArray when = b.mid(24, 8);
            for (int i = 0; i < 3; ++i) {
                QByteArray h(51, '\0');   // USBPCAP_BUFFER_ISOCH_HEADER with one packet
                h[0] = 51, h[16] = 1, h[17] = 1, h[19] = 7, h[21] = 1, h[22] = 0, h[31] = 1;
                b += when + QByteArray::fromHex("3300000033000000") + h;
            }
        }, false, QStringLiteral("has 3 sound or picture transfers (isochronous); they are not shown."), usbCount(whole));
    }

    void incomplete() {
        const auto none = [](QByteArray&) {};
        changed(none, true, QStringLiteral("is missing: no USB transfers are shown."), 0);
        changed([](QByteArray& b) { b.clear(); }, false, QStringLiteral("is empty: no USB transfers were recorded."), 0);
        changed([](QByteArray& b) { b.truncate(24); }, false, QStringLiteral("holds no complete packet: no USB transfers are shown."), 0);
        changed([](QByteArray& b) { b.truncate(10); }, false, QStringLiteral("holds no complete packet: no USB transfers are shown."), 0);
        changed([](QByteArray& b) { b.chop(1); }, false, QStringLiteral("ends in the middle of a packet; everything before it is shown."), 155);
        changed([](QByteArray& b) { b.chop(30 + 12); }, false, QStringLiteral("ends in the middle of a packet; everything before it is shown."), 155);
        changed([](QByteArray& b) { b += QByteArray(4096, '\0'); }, false, QStringLiteral("is damaged in places; what could be read is shown."), 156);
        changed([](QByteArray& b) { b.fill('x'); }, false, QStringLiteral("is damaged: no USB transfers are shown."), 0);
    }

    void commandLine() {
        QTemporaryDir home;
        const auto run = [&](const QStringList& args) {
            QProcess c;
            QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
            env.insert(QStringLiteral("LIBRETAP_HOME"), home.path());
            c.setProcessEnvironment(env);
            c.start(QStringLiteral(CLI_PATH), args);
            c.waitForFinished(30000);
            return c.exitCode() ? QByteArray("FAILED ") + c.readAllStandardError() + c.readAllStandardOutput() : c.readAllStandardOutput();
        };
        const QJsonObject o = QJsonDocument::fromJson(run({QStringLiteral("show"), kZip, QStringLiteral("--json")})).object();
        int usb = 0;
        for (const QJsonValue& v : o.value(QStringLiteral("rows")).toArray())
            if (v[QStringLiteral("who")].toString().contains(QLatin1String("USB"))) ++usb;
        QCOMPARE(usb, 156);
        const QByteArray text = run({QStringLiteral("show"), kZip});
        QVERIFY2(text.contains("Lab Instrument (USB 1234:5678)") && text.contains("CMD00049") && text.contains("click"), text.constData());
        QCOMPARE(QDir(home.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);   // the same ZIP: unpacked once
        const QByteArray st = run({QStringLiteral("stats"), kZip});
        QVERIFY2(st.contains("usb 1234:5678: "), st.constData());
        const QByteArray ex = run({QStringLiteral("export"), kZip, QStringLiteral("--ai"), home.filePath(QStringLiteral("ai"))});
        QFile f(home.filePath(QStringLiteral("ai/traffic.txt")));
        QVERIFY2(f.open(QIODevice::ReadOnly), ex.constData());
        const QByteArray traffic = f.readAll();
        QVERIFY(traffic.contains("CMD00000") && traffic.contains("CMD00049"));
        // added to another recording, from the ZIP, too
        Project p;
        QVERIFY(Project::create(home.filePath(QStringLiteral("rec")), &p, nullptr) && p.save(nullptr));
        const QByteArray im = run({QStringLiteral("import"), home.filePath(QStringLiteral("rec")), kZip});
        QVERIFY2(!im.startsWith("FAILED"), im.constData());
        QVERIFY(run({QStringLiteral("show"), QStringLiteral("rec")}).contains("CMD00049"));
    }

    void badZips() {
        QFile f(kZip);
        QVERIFY(f.open(QIODevice::ReadOnly));
        const QByteArray good = f.readAll();
        const auto tryIt = [&](const QByteArray& b) {
            const QString z = dir_.filePath(QStringLiteral("z%1.zip").arg(++n_));
            QFile o(z);
            QString err;
            if (!o.open(QIODevice::WriteOnly) || o.write(b) != b.size()) return QStringLiteral("cannot write");
            o.close();
            const QString got = openZip(z, dir_.filePath(QStringLiteral("ws")), &err);
            return got.isEmpty() ? err : QString();
        };
        QCOMPARE(tryIt(good), QString());
        QVERIFY(tryIt(good.left(good.size() / 2)).endsWith(QLatin1String("is not a complete ZIP file")));
        QByteArray b = good;
        const qsizetype at = b.indexOf("usb.pcap") + 2000;
        b[at] = char(b[at] ^ 0x55);
        QVERIFY(tryIt(b).contains(QLatin1String("is damaged")));
        b = good;
        b.replace("20260101-000000-TESTPC/usb.pcap", "../../01-000000-TESTPC/usb.pcap");
        QVERIFY(tryIt(b).contains(QLatin1String("outside its folder")));
        QCOMPARE(QDir(dir_.filePath(QStringLiteral("ws"))).entryList(QDir::Dirs | QDir::NoDotAndDotDot).size(), 1);   // nothing left of the bad ones
    }
};

QTEST_GUILESS_MAIN(TestTickUsb)
#include "test_tickusb.moc"
