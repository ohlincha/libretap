// The logic analyser: packet escaping, the capture request's bytes, reading a capture from the board (through
// the simulated board and a scripted one), the per-channel summary, exports, and captures in a recording.
#include <QFile>
#include <QJsonArray>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include "core/logic.h"
#include "core/logicboard.h"
#include "core/project.h"
#include "core/session.h"
#include "core/timeline.h"

using namespace lt;

namespace {
// A board that answers from a script: the ID, CAPTURE_STARTED, then the reply given (in pieces).
class ScriptedBoard : public QIODevice {
public:
    QByteArray written, capture;
    bool answerCapture = true;
    ScriptedBoard() { open(QIODevice::ReadWrite); }
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return out_.size() + QIODevice::bytesAvailable(); }

protected:
    qint64 readData(char* d, qint64 max) override {
        const qint64 n = std::min<qint64>(max, out_.size());
        memcpy(d, out_.constData(), size_t(n));
        out_.remove(0, int(n));
        return n;
    }
    qint64 writeData(const char* d, qint64 len) override {
        written += QByteArray(d, int(len));
        in_ += QByteArray(d, int(len));
        QByteArray body;
        while (takeLogicPacket(&in_, &body)) {
            if (body == QByteArray(1, '\0')) send("LOGIC_ANALYZER_PICO_2_V6_0\r\nFREQ:100000000\r\nBLASTFREQ:200000000\r\nBUFFER:393216\r\nCHANNELS:24\r\n");
            else if (body.size() == 49) {
                send("CAPTURE_STARTED\r\n");
                LogicRequest r;
                parseLogicRequest(body, &r);
                // the immediate capture always fires; an edge only when asked to
                if (answerCapture || r.type == LogicTriggerType::Complex) {
                    const QByteArray c = capture;
                    QTimer::singleShot(5, this, [this, c] { send(c.left(3)); });   // in pieces, as USB delivers it
                    QTimer::singleShot(10, this, [this, c] { send(c.mid(3)); });
                }
            }
        }
        return len;
    }

private:
    void send(const QByteArray& b) {
        out_ += b;
        QTimer::singleShot(0, this, [this] { emit readyRead(); });
    }
    QByteArray in_, out_;
};

QByteArray reply(const QByteArray& samples) {
    QByteArray r(4, '\0');
    qToLittleEndian<quint32>(quint32(samples.size()), reinterpret_cast<uchar*>(r.data()));
    return r + samples + QByteArray(1, '\0');
}

// CH1: 4-sample pulses every 100 samples; CH2 high; CH3 one change
LogicCapture synthetic(int n = 1000) {
    LogicCapture c;
    c.samples.resize(n);
    for (int i = 0; i < n; ++i) c.samples[i] = char(((i % 100) >= 10 && (i % 100) < 14 ? 1 : 0) | 2 | (i >= 500 ? 4 : 0));
    c.rate = 100e6;
    c.trigger = 100;
    c.triggered = true;
    c.triggerText = QStringLiteral("rising edge on CH1");
    for (int k = 0; k < kLogicChannels; ++k) c.names << QStringLiteral("CH%1").arg(k + 1);
    c.t = 1796031300.0;
    return c;
}
}  // namespace

class TestLogic : public QObject {
    Q_OBJECT
private slots:
    void packetEscaping() {
        QCOMPARE(logicPacket(QByteArray(1, '\0')).toHex(), QByteArray("55aa00aa55"));
        const QByteArray body = QByteArray::fromHex("01aa55f002");
        const QByteArray p = logicPacket(body);
        QCOMPARE(p.toHex(), QByteArray("55aa01f05af0a5f00002aa55"));
        QByteArray buf = QByteArray::fromHex("ffee") + p + logicPacket("x");
        QByteArray got;
        QVERIFY(takeLogicPacket(&buf, &got));
        QCOMPARE(got, body);
        QVERIFY(takeLogicPacket(&buf, &got));
        QCOMPARE(got, QByteArray("x"));
        QVERIFY(!takeLogicPacket(&buf, &got));
        QByteArray half = p.left(5);
        QVERIFY(!takeLogicPacket(&half, &got));   // incomplete: kept
        half += p.mid(5);
        QVERIFY(takeLogicPacket(&half, &got));
        QCOMPARE(got, body);
    }

    void requestBytes() {
        // struct.pack("<BBBxH24sBxIIIBBBx", …) from the Python client
        LogicRequest r;
        r.pre = 1000;
        r.post = 9000;
        QCOMPARE(logicRequestBody(r).mid(1).toHex(),
                 QByteArray("000000000000000102030405060700000000000000000000000000000000080000e1f505e80300002823000000000000"));
        QCOMPARE(logicRequestBody(r).size(), 49);
        QCOMPARE(logicRequestBody(r)[0], char(1));
        LogicSettings s;
        s.mode = LogicMode::Now;
        s.window = 10e-6;
        const LogicRequest now = logicRequestFor(s, LogicBoardInfo(), true, 0);
        QCOMPARE(logicRequestBody(now).mid(1).toHex(),
                 QByteArray("010701000000000102030405060700000000000000000000000000000000080000e1f505"
                            "14000000d403000000000000"));
        LogicRequest back;
        QVERIFY(parseLogicRequest(logicRequestBody(now), &back));
        QCOMPARE(back.pre + back.post, 1000u);
        QCOMPARE(int(back.type), int(LogicTriggerType::Complex));
        // falling edge on CH3, 10 % before the trigger
        s.mode = LogicMode::Normal;
        s.channel = 2;
        s.rising = false;
        s.window = 3.9e-3;
        const LogicRequest e = logicRequestFor(s, LogicBoardInfo(), false);
        QCOMPARE(e.channel, 2);
        QCOMPARE(e.invertedOrCount, 1);
        QCOMPARE(e.pre + e.post, 390000u);
        QCOMPARE(e.pre, 39000u);
        // longer windows: a lower rate, never more than the buffer
        for (double w : logicWindows()) {
            const double rate = logicRateFor(w, LogicBoardInfo());
            QVERIFY(w * rate <= 393216.5);
            QVERIFY(std::fmod(1e9 / rate, 1.0) == 0);   // whole nanoseconds per sample (VCD)
        }
        QCOMPARE(logicRateFor(10e-3, LogicBoardInfo()), 25e6);
    }

    void boardInfo() {
        LogicBoardInfo i;
        for (const char* l : {"LOGIC_ANALYZER_PICO_2_V6_0\r", "FREQ:100000000", "BLASTFREQ:200000000", "BUFFER:393216", "CHANNELS:24"})
            QVERIFY(i.parseLine(QString::fromLatin1(l)));
        QCOMPARE(i.id, QStringLiteral("LOGIC_ANALYZER_PICO_2_V6_0"));
        QCOMPARE(i.buffer, 393216);
        QVERIFY(i.complete());
        QVERIFY(!i.parseLine(QStringLiteral("hello")));
    }

    void decodeCapture() {
        auto* dev = new ScriptedBoard;
        QByteArray samples(1000, '\0');
        for (int i = 0; i < 1000; ++i) samples[i] = char(i % 7 == 0 ? 0x81 : 0x01);
        dev->capture = reply(samples);
        LogicBoard b;
        b.openDevice(dev, QStringLiteral("test"), false);
        QString err;
        QVERIFY2(b.waitReady(&err), qPrintable(err));
        QCOMPARE(b.info().id, QStringLiteral("LOGIC_ANALYZER_PICO_2_V6_0"));
        LogicSettings s;
        s.mode = LogicMode::Normal;
        s.window = 10e-6;
        LogicCapture c;
        QVERIFY2(b.capture(s, {}, &c, &err, 2000), qPrintable(err));
        QCOMPARE(c.samples, samples);
        QCOMPARE(c.trigger, 100);
        QVERIFY(c.triggered);
        QCOMPARE(c.rate, 100e6);
        QVERIFY(c.bit(7, 7));
        QVERIFY(!c.bit(8, 7));
        QCOMPARE(c.names.size(), kLogicChannels);
    }

    void autoFallsBackToImmediate() {
        auto* dev = new ScriptedBoard;
        dev->answerCapture = false;   // the edge never comes
        dev->capture = reply(QByteArray(1000, '\x02'));
        LogicBoard b;
        b.openDevice(dev, QStringLiteral("test"), false);
        QString err;
        QVERIFY(b.waitReady(&err));
        LogicSettings s;
        s.mode = LogicMode::Auto;
        s.window = 10e-6;
        LogicCapture c;
        QElapsedTimer t;
        t.start();
        QVERIFY2(b.capture(s, {}, &c, &err, 8000), qPrintable(err));
        QVERIFY(t.elapsed() < 4500);
        QVERIFY(!c.triggered);
        QCOMPARE(c.triggerText, QStringLiteral("immediate"));
        // the board was told to stop waiting (0xFF) before the immediate request
        const int ff = int(dev->written.lastIndexOf(char(0xFF)));
        QVERIFY(ff > 0);
        QByteArray rest = dev->written.mid(ff + 1), body;
        QVERIFY(takeLogicPacket(&rest, &body));
        LogicRequest r;
        QVERIFY(parseLogicRequest(body, &r));
        QCOMPARE(int(r.type), int(LogicTriggerType::Complex));
        QCOMPARE(r.channel, 7);
        // Normal waits; cancel() stops it
        s.mode = LogicMode::Normal;
        QVERIFY(!b.capture(s, {}, &c, &err, 400));
        QVERIFY(err.contains(QStringLiteral("no trigger")));
        QTRY_VERIFY(!b.busy());
    }

    void simulatedBoard() {
        LogicBoard b;
        QString err;
        QVERIFY(b.open(QStringLiteral("sim"), &err));
        QVERIFY2(b.waitReady(&err), qPrintable(err));
        QVERIFY(b.simulated());
        LogicSettings s;
        s.mode = LogicMode::Normal;
        s.channel = 0;
        s.window = 20e-6;
        LogicCapture c;
        QVERIFY2(b.capture(s, {}, &c, &err, 3000), qPrintable(err));
        QCOMPARE(c.count(), 2000);
        QVERIFY(c.triggered);
        QVERIFY(c.bit(c.trigger, 0));          // the rising edge is at the trigger
        QVERIFY(!c.bit(c.trigger - 1, 0));
        const ChannelSummary ch1 = summarise(c, 0);
        QCOMPARE(ch1.commonHigh.front().first, 40.0);   // 40 ns pulses every 1 µs
        QCOMPARE(ch1.periodNs, 1000.0);
        QVERIFY(summarise(c, 5).steady);
        // CH6 never changes: Auto captures at once instead, Normal waits
        s.mode = LogicMode::Auto;
        s.channel = 5;
        QVERIFY2(b.capture(s, {}, &c, &err, 3000), qPrintable(err));
        QVERIFY(!c.triggered);
        s.mode = LogicMode::Normal;
        QVERIFY(!b.capture(s, {}, &c, &err, 400));
        QTRY_VERIFY(!b.busy());
        s.mode = LogicMode::Now;
        s.window = 3.9e-3;
        QVERIFY2(b.capture(s, {}, &c, &err, 5000), qPrintable(err));
        QCOMPARE(c.count(), 390000);
        QVERIFY(summarise(c, 1).text.contains(QStringLiteral("pulses")));   // the serial line
    }

    void summary() {
        const LogicCapture c = synthetic();
        const ChannelSummary s1 = summarise(c, 0);
        QVERIFY(!s1.steady);
        QCOMPARE(s1.pulses, 10);
        QCOMPARE(s1.shortestHighNs, 40.0);
        QCOMPARE(s1.shortestLowNs, 960.0);
        QCOMPARE(s1.commonHigh.front().first, 40.0);
        QCOMPARE(s1.commonHigh.front().second, 10);
        QCOMPARE(s1.periodNs, 1000.0);
        QVERIFY2(s1.text.contains(QStringLiteral("10 pulses")) && s1.text.contains(QStringLiteral("every 1 µs (1 MHz)")), qPrintable(s1.text));
        const ChannelSummary s2 = summarise(c, 1);
        QVERIFY(s2.steady && s2.high);
        QCOMPARE(s2.text, QStringLiteral("steady high"));
        QVERIFY(summarise(c, 2).text.startsWith(QStringLiteral("one change, low → high")));
        QCOMPARE(summarise(c, 3).text, QStringLiteral("steady low"));
        QVERIFY(logicSummaryText(c).startsWith(QStringLiteral("10 µs at 100 MHz, rising edge on CH1")));
        QCOMPARE(timeText(8.68e-6), QStringLiteral("8.68 µs"));
        QCOMPARE(timeText(3.9e-3), QStringLiteral("3.9 ms"));
        QCOMPARE(freqText(115200), QStringLiteral("115 kHz"));
    }

    void unfilledStart() {
        // the board can leave the start of the pre-trigger region at 0 on every channel
        QByteArray s(100, '\x03');
        for (int i = 0; i < 9; ++i) s[i] = 0;
        QCOMPARE(logicValidFrom(s, 10), 9);
        QCOMPARE(logicValidFrom(s, 5), 5);      // never past the trigger
        s[0] = 1;
        QCOMPARE(logicValidFrom(s, 10), 0);
        LogicCapture c = synthetic();
        for (int i = 0; i < 50; ++i) c.samples[i] = 0;
        c.validFrom = logicValidFrom(c.samples, c.trigger);
        QCOMPARE(c.validFrom, 50);
        QCOMPARE(summarise(c, 1).text, QStringLiteral("steady high"));   // the zeros are not a pulse
    }

    void exports() {
        LogicCapture c = synthetic(300);
        c.enabled = 0x03;
        c.names[0] = QStringLiteral("pin 1");
        const QList<QByteArray> rows = logicCsv(c).split('\n');
        QCOMPARE(rows[0], QByteArray("time_us,\"pin 1\",\"CH2\""));
        QCOMPARE(rows[1], QByteArray("-1.000,0,1"));
        QCOMPARE(rows[2], QByteArray("-0.900,1,1"));
        QCOMPARE(rows[3], QByteArray("-0.860,0,1"));
        const QByteArray v = logicVcd(c);
        QVERIFY(v.contains("$timescale 1 ns $end"));
        QVERIFY(v.contains("$var wire 1 a pin_1 $end"));
        QVERIFY(v.contains("#100\n1a\n#140\n0a\n"));
        QVERIFY(!v.contains("1b\n#"));   // CH2 never changes after the start
    }

    void inRecording() {
        QTemporaryDir ws;
        LogicCapture c = synthetic();
        c.names[0] = QStringLiteral("pin 1");
        c.board = QStringLiteral("LOGIC_ANALYZER_PICO_2_V6_0");
        QString folder, err;
        QVERIFY2(saveLogicRecording(c, QStringLiteral("bench"), &folder, &err, ws.path()), qPrintable(err));
        QVERIFY(folder.endsWith(QStringLiteral("-bench")));
        Project p;
        QVERIFY2(Project::load(folder, &p, &err), qPrintable(err));
        QCOMPARE(int(p.sessions.size()), 1);
        const Session& s = p.sessions[0].session;
        QVERIFY(s.hasSourceKind(QStringLiteral("logic")));
        QCOMPARE(s.count(QStringLiteral("logic")), 1);
        const Event* ev = nullptr;
        for (const Event& e : s.events)
            if (e.kind == QLatin1String("logic")) ev = &e;
        QVERIFY(ev);
        LogicCapture back;
        QVERIFY2(loadLogicCapture(s.folder, ev->o, &back, &err), qPrintable(err));
        QCOMPARE(back.samples, c.samples);
        QCOMPARE(back.name(0), QStringLiteral("pin 1"));
        QCOMPARE(back.trigger, c.trigger);
        QCOMPARE(back.rate, c.rate);
        // the timeline lists it
        Timeline tl;
        tl.build(p);
        bool listed = false;
        for (const TItem& it : tl.rows) {
            const RowText r = describe(p, it);
            if (r.who == QLatin1String("Logic analyser")) listed = r.text.contains(QStringLiteral("100 MHz"));
        }
        QVERIFY(listed);
        // a second capture in the same session gets the next number
        SessionWriter w;
        QVERIFY(w.create(ws.filePath(QStringLiteral("s2")), {}, &err));
        QJsonObject e1, e2;
        QVERIFY(writeLogicCapture(&w, c, &e1, &err));
        QVERIFY(writeLogicCapture(&w, c, &e2, &err));
        QCOMPARE(e2.value(QStringLiteral("file")).toString(), QStringLiteral("raw/logic_002.bin"));
        QCOMPARE(w.sources().size(), 1);
    }
};

QTEST_GUILESS_MAIN(TestLogic)
#include "test_logic.moc"
