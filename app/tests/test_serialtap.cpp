// The serial tap with pseudo-terminals standing in for the two USB adapters (Linux openpty): what is written into
// the masters must come out as chunks in the session, with marks in between, and raw bytes in raw/.
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <fcntl.h>
#include <pty.h>
#include <termios.h>
#include <unistd.h>

#include "core/recorder.h"
#include "core/serialtap.h"
#include "core/session.h"

using namespace lt;

namespace {
struct Pty {
    int master = -1, slave = -1;
    QString path;
    bool open() {
        char name[256];
        if (openpty(&master, &slave, name, nullptr, nullptr) != 0) return false;
        termios t;
        tcgetattr(slave, &t);
        cfmakeraw(&t);
        tcsetattr(slave, TCSANOW, &t);
        path = QString::fromLocal8Bit(name);
        return true;
    }
    void write(const QByteArray& b) const { QVERIFY(::write(master, b.constData(), size_t(b.size())) == b.size()); }
    ~Pty() {
        if (master >= 0) ::close(master);
        if (slave >= 0) ::close(slave);
    }
};

void wait(int ms) { QTest::qWait(ms); }
}  // namespace

class TestSerialTap : public QObject {
    Q_OBJECT
private slots:
    void record() {
        Pty a, b;
        QVERIFY(a.open() && b.open());
        QTemporaryDir ws;
        Recorder rec;
        RecordOptions o;
        o.workspace = ws.path();
        o.tapConfig.portA = a.path;
        o.tapConfig.portB = b.path;
        o.tapConfig.nameB = QStringLiteral("CORA");
        QString err;
        QVERIFY2(rec.start(o, &err), qPrintable(err));
        wait(200);
        a.write("*IDN?\r");
        wait(100);
        b.write("CORA,");
        wait(5);
        b.write("5000\r\n");                                   // two pieces, one chunk
        wait(200);
        QCOMPARE(rec.mark(QStringLiteral("integration 1 s")), 1);
        a.write("SET 1\r");
        wait(8);
        b.write("OK\r\n");                                     // within the gap, but the other side: own chunk
        wait(200);
        QCOMPARE(rec.sync(), 1);
        const QString folder = rec.sessionFolder();
        const QJsonObject st = rec.status();
        QCOMPARE(st.value(QStringLiteral("stats")).toObject().value(QStringLiteral("bytes_a")).toInt(), 12);
        rec.stop();

        Session s;
        QVERIFY(Session::load(folder, &s, &err));
        QStringList seq;
        for (const Event& e : s.events) {
            if (e.kind == QLatin1String("data")) seq << e.str("dir") + QLatin1Char(':') + QString::fromLatin1(e.bytes());
            else if (e.kind == QLatin1String("mark")) seq << QStringLiteral("mark:") + e.str("note");
            else if (e.kind == QLatin1String("sync")) seq << QStringLiteral("sync");
        }
        QCOMPARE(seq, (QStringList{QStringLiteral("a:*IDN?\r"), QStringLiteral("b:CORA,5000\r\n"), QStringLiteral("mark:integration 1 s"),
                                   QStringLiteral("a:SET 1\r"), QStringLiteral("b:OK\r\n"), QStringLiteral("sync")}));
        const QJsonObject src = s.source(QStringLiteral("tap"));
        QCOMPARE(src.value(QStringLiteral("kind")).toString(), QStringLiteral("serial-tap"));
        QCOMPARE(src.value(QStringLiteral("names")).toObject().value(QStringLiteral("b")).toString(), QStringLiteral("CORA"));
        QCOMPARE(s.count(QStringLiteral("config")), 1);
        QFile ra(folder + QStringLiteral("/raw/a.bin")), rb(folder + QStringLiteral("/raw/b.bin"));
        QVERIFY(ra.open(QIODevice::ReadOnly) && rb.open(QIODevice::ReadOnly));
        QCOMPARE(ra.readAll(), QByteArray("*IDN?\rSET 1\r"));
        QCOMPARE(rb.readAll(), QByteArray("CORA,5000\r\nOK\r\n"));
        QVERIFY(QFile::exists(rec.projectFolder() + QStringLiteral("/project.json")));
    }

    void floatingInputIsCalledNoise() {
        // the FTIR bench's I/O socket: 0xFF over and over on one lead, nothing on the other
        Pty a, b;
        QVERIFY(a.open() && b.open());
        QTemporaryDir ws;
        Recorder rec;
        RecordOptions o;
        o.workspace = ws.path();
        o.tapConfig.portA = a.path;
        o.tapConfig.portB = b.path;
        QString err;
        QVERIFY2(rec.start(o, &err), qPrintable(err));
        QStringList statuses;
        connect(&rec, &Recorder::recorded, this, [&](const QJsonObject& e) {
            if (e.value(QStringLiteral("kind")).toString() == QLatin1String("status")) statuses << e.value(QStringLiteral("text")).toString();
        });
        wait(100);
        for (int i = 0; i < 4; ++i) {
            a.write(QByteArray(100, char(0xFF)));
            wait(150);
        }
        const QString folder = rec.sessionFolder();
        rec.stop();
        const QString all = statuses.join(QLatin1Char('\n'));
        QVERIFY2(all.contains(QStringLiteral("floating input")), qPrintable(all));
        QVERIFY(all.contains(QStringLiteral("all 0xFF")));
        QVERIFY(!all.contains(QStringLiteral("line b")));   // the quiet lead is not noise
        Session s;
        QVERIFY(Session::load(folder, &s, &err));
        int noise = 0;
        for (const Event& e : s.events) noise += e.kind == QLatin1String("status") && e.str("problem") == QLatin1String("noise");
        QCOMPARE(noise, 1);   // said once, and kept in the recording
    }

    void listenOnly() {
        // nothing may ever be written to the tap's ports: the master side must stay silent
        Pty a, b;
        QVERIFY(a.open() && b.open());
        QTemporaryDir ws;
        Recorder rec;
        RecordOptions o;
        o.workspace = ws.path();
        o.tapConfig.portA = a.path;
        o.tapConfig.portB = b.path;
        QVERIFY(rec.start(o, nullptr));
        a.write("ping\r");
        wait(150);
        rec.mark(QStringLiteral("x"));
        rec.stop();
        for (int fd : {a.master, b.master}) {
            char buf[64];
            fcntl(fd, F_SETFL, O_NONBLOCK);
            QCOMPARE(::read(fd, buf, sizeof buf), ssize_t(-1));   // EAGAIN: nothing arrived from our side
        }
    }

    void refusesBadSetup() {
        Recorder rec;
        RecordOptions o;
        QTemporaryDir ws;
        o.workspace = ws.path();
        o.tapConfig.portA = QStringLiteral("/dev/does-not-exist-a");
        o.tapConfig.portB = QStringLiteral("/dev/does-not-exist-b");
        QString err;
        QVERIFY(!rec.start(o, &err));
        QVERIFY(err.contains(QStringLiteral("cannot open")));
        QVERIFY(QDir(ws.path()).entryList(QDir::Dirs | QDir::NoDotAndDotDot).isEmpty());   // no empty recording left
        o.tapConfig.portB = o.tapConfig.portA;
        QVERIFY(!rec.start(o, &err));
        QVERIFY(err.contains(QStringLiteral("same port")));
    }

    void guess() {
        Pty a;
        QVERIFY(a.open());
        QTimer talk;
        connect(&talk, &QTimer::timeout, this, [&] { a.write("MEAS?\r"); });
        talk.start(20);
        const BaudGuess g = guessBaud({a.path}, 0.1);
        QCOMPARE(g.rows.size(), commonBauds().size());
        QVERIFY(g.sure);                                     // a pty ignores the rate: text at every rate
        QVERIFY(g.baud > 0);
        QVERIFY(!g.sentence.isEmpty());
        QCOMPARE(g.leads.size(), size_t(1));
        QVERIFY(g.leadSentence.isEmpty());                   // one lead alone: nothing to compare it with
    }

    // Two leads, only one of them carrying traffic: the verdict must name the silent one (the Shimadzu case,
    // where a lead sat on a pin that carries no RS-232 and the combined verdict said nothing about it).
    void guessNamesTheSilentLead() {
        Pty a, b;
        QVERIFY(a.open());
        QVERIFY(b.open());
        QTimer talk;
        connect(&talk, &QTimer::timeout, this, [&] { a.write("MEAS?\r"); });
        talk.start(20);
        const BaudGuess g = guessBaud({a.path, b.path}, 0.1);
        QCOMPARE(g.leads.size(), size_t(2));
        QCOMPARE(g.leads[0].name, QStringLiteral("line a"));
        QVERIFY(g.leads[0].bytes > 0);
        QCOMPARE(g.leads[1].bytes, qint64(0));
        QVERIFY(g.leadSentence.contains(QStringLiteral("line b")));
        QVERIFY(g.leadSentence.contains(QStringLiteral("nothing arrived")));
    }
};

QTEST_GUILESS_MAIN(TestSerialTap)
#include "test_serialtap.moc"
