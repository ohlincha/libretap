// What the first real captures taught (2026-11-30): noise is not traffic, 7 data bits with parity are found, the
// sides of a serial tap are decided by content (or by a Tick source of the same bytes), never by timing alone, and
// Tick's own direction is never turned round; key frames leave out telemetry.
#include <QImage>
#include <QJsonArray>
#include <QTemporaryDir>
#include <QtTest>

#include "core/analysis.h"
#include "core/serialtap.h"
#include "core/util.h"

using namespace lt;

namespace {
// 7 data bits + parity, as an 8N1 reader sees them
QByteArray withParity(const QByteArray& text, char parity) {
    QByteArray out;
    for (char c : text) {
        unsigned x = uchar(c) & 0x7F, ones = 0;
        for (int i = 0; i < 7; ++i) ones += (x >> i) & 1;
        const bool set = parity == 'O' ? ones % 2 == 0 : ones % 2 == 1;
        out += char(x | (set ? 0x80 : 0));
    }
    return out;
}

// the Shimadzu UV-2101PC's framing: ENQ payload checksum NUL, answers end in EOT, ACK as the heartbeat
QByteArray shimadzu(const QByteArray& payload, bool answer) {
    unsigned sum = 0;
    for (char c : payload) sum += uchar(c);
    QByteArray f = "\x05" + payload + char((sum & 0x3F) | 0x40) + QByteArray(1, '\0');
    return answer ? f + "\x04" : f;
}

QJsonObject data(const QString& src, const QString& dir, const QByteArray& b) {
    return {{QStringLiteral("src"), src}, {QStringLiteral("dir"), dir}, {QStringLiteral("hex"), QString::fromLatin1(b.toHex())}};
}

struct Rec {
    QTemporaryDir dir;
    Project p;
    Timeline tl;
    // one session: a serial tap (kind serial-tap) and, optionally, Tick's COM1 (api-serial) of the same link
    template <class F> bool make(bool withTick, F fill) {
        const QString folder = dir.filePath(QStringLiteral("rec"));
        if (!Project::create(folder, &p, nullptr)) return false;
        SessionWriter w;
        w.create(folder + QStringLiteral("/s"), {}, nullptr);
        QJsonArray src{QJsonObject{{QStringLiteral("id"), QStringLiteral("tap")}, {QStringLiteral("kind"), QStringLiteral("serial-tap")}},
                       QJsonObject{{QStringLiteral("id"), QStringLiteral("camera")}, {QStringLiteral("kind"), QStringLiteral("camera")}}};
        if (withTick)
            src.append(QJsonObject{{QStringLiteral("id"), QStringLiteral("com1")}, {QStringLiteral("kind"), QStringLiteral("api-serial")},
                                   {QStringLiteral("label"), QStringLiteral("COM1 (VENDOR.EXE)")}});
        w.setSources(src);
        fill(w, folder + QStringLiteral("/s"));
        w.finish();
        p.addSession(folder + QStringLiteral("/s"), nullptr);
        p.save(nullptr);
        if (!Project::load(folder, &p, nullptr)) return false;
        tl.build(p);
        return true;
    }
};
}  // namespace

class TestNoise : public QObject {
    Q_OBJECT
private slots:
    void noiseIsNotTraffic() {
        QVERIFY(lookAt(QByteArray(725509, char(0xFF))).noise());                          // FTIR bench I/O socket
        QByteArray pickup;                                                                // irregular pickup: noise
        for (int i = 0; i < 300; ++i) pickup += char(i % 7 ? 0 : (i % 3 ? 0xFC : 0x92));
        QVERIFY(lookAt(pickup).noise());
        QCOMPARE(lookAt(QByteArray(20, '\0')).describe(), QStringLiteral("20 bytes, all 0x00"));
        QVERIFY(!lookAt("SYST:STAT?\nREG:SCAN:DATA?\n0.1379,0.1380\n").noise());
        QVERIFY(!lookAt(QByteArray(4, char(0xFF))).noise());                              // too little to say
        QVERIFY(noiseSentence(QStringLiteral("line a"), lookAt(QByteArray(300, char(0xFF)))).contains(QStringLiteral("floating input")));
    }

    // The Shimadzu tap on 30 November 2026 recorded only 0x00 and 0xE0 at 57600 baud, and LibreTap called it a
    // floating input and sent the operator back to the wiring. It was the UV-2101PC's own 9600 7O1 traffic read
    // at six times its rate: simulating that traffic through a 57600 8N1 receiver gives those two values and no
    // others. Run-shaped bytes and nothing else mean a live line at the wrong rate, not a dead lead.
    void aLiveLineReadTooFast() {
        QByteArray fast;
        for (int i = 0; i < 160; ++i) fast += i % 3 ? '\0' : char(0xE0);
        const ByteLook l = lookAt(fast);
        QVERIFY(l.oversampled());
        QVERIFY(!l.noise());
        QVERIFY(l.describe().contains(QStringLiteral("too fast")));

        BaudGuess g;                                                                      // the verdict must say so
        g.rows.push_back({9600, 0, 0, {}, lookAt(QByteArray())});
        g.rows.push_back({57600, fast.size(), 0, fast.left(40), l});
        judgeBaud(&g);
        QVERIFY(!g.noise);
        QVERIFY(g.sentence.contains(QStringLiteral("live line")));
        QVERIFY(g.sentence.contains(QStringLiteral("below")));
    }

    void sevenBitsWithParity() {
        QByteArray traffic;
        for (int i = 0; i < 40; ++i)
            traffic += shimadzu("W1F40", false) + "\x06" + shimadzu("R00A3F" + QByteArray::number(i % 10), true);
        const ByteLook odd = lookAt(withParity(traffic, 'O'));
        QCOMPARE(odd.parity, 'O');
        QCOMPARE(odd.format(), QStringLiteral("7O1"));
        QVERIFY(odd.score() > 0.9);
        QVERIFY(!odd.noise());
        QCOMPARE(lookAt(withParity("MEAS?\r\nM 0.1234 V\r\n", 'E').repeated(10)).format(), QStringLiteral("7E1"));
        QCOMPARE(lookAt("MEAS?\r\nM 0.1234 V\r\n").format(), QStringLiteral("8N1"));     // plain ASCII: no parity bit
    }

    void baudVerdict() {
        BaudGuess g;
        for (int b : commonBauds()) g.rows.push_back({b, 0, 0, {}, lookAt({})});
        judgeBaud(&g);
        QCOMPARE(g.baud, 0);
        QVERIFY(g.sentence.startsWith(QStringLiteral("Nothing arrived")));
        // pickup at two rates: no speed, and it says why
        g.rows[3].look = lookAt(QByteArray(6755, '\0')), g.rows[3].bytes = 6755;
        g.rows[8].look = lookAt(QByteArray(20, char(0xE0))), g.rows[8].bytes = 20;
        judgeBaud(&g);
        QCOMPARE(g.baud, 0);
        QVERIFY(g.noise);
        QVERIFY(g.sentence.contains(QStringLiteral("floating input")));
        // 7O1 traffic at 9600 among the noise: found, with its format
        QByteArray t;
        for (int i = 0; i < 20; ++i) t += shimadzu("W1F40", false) + "\x06";
        g.rows[5].look = lookAt(withParity(t, 'O')), g.rows[5].bytes = t.size();
        judgeBaud(&g);
        QCOMPARE(g.baud, 9600);
        QVERIFY(g.sure);
        QCOMPARE(g.format, QStringLiteral("7O1"));
        QVERIFY(g.sentence.contains(QStringLiteral("odd parity")));
        QVERIFY(g.toJson().value(QStringLiteral("confidence")).toDouble() > 0.9);
    }

    void contentDecidesTheSides() {
        // the Lambda 750 case: the PC polls REG:SCAN:DATA? and asks again 5 ms after each answer, the instrument
        // takes 150 ms to answer. The old timing rule turned this round; content keeps it as wired.
        Rec r;
        QVERIFY(r.make(false, [](SessionWriter& w, const QString&) {
            double t = 1000;
            for (int i = 0; i < 60; ++i) {
                w.event(t, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), "REG:SCAN:DATA?\n"));
                w.event(t + 0.150, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), "0." + QByteArray::number(1000 + i) + "\n"));
                t += 0.155;
            }
        }));
        QStringList notes;
        const auto msgs = messages(r.p, r.tl, &notes);
        QCOMPARE(msgs.front().role, 0);
        QVERIFY(msgs.front().family.contains(QStringLiteral("→ REG:SCAN:DATA?")));
        QVERIFY2(notes.join(QLatin1Char(' ')).contains(QStringLiteral("content decides")), qPrintable(notes.join(QLatin1Char('\n'))));
        QVERIFY(!notes.join(QLatin1Char(' ')).contains(QStringLiteral("analysed that way")));
        const auto ex = exchanges(msgs);
        QVERIFY(!ex.empty());
        QCOMPARE(ex.front().questionText.left(8), QStringLiteral("REG:SCAN"));
    }

    void contentTurnsRoundAReversedTap() {
        // leads on the wrong adapters: the commands arrive on line b
        Rec r;
        QVERIFY(r.make(false, [](SessionWriter& w, const QString&) {
            double t = 1000;
            for (int i = 0; i < 30; ++i) {
                w.event(t, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), "SYST:STAT?\n"));
                w.event(t + 0.01, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), "0T calibration\n"));
                t += 0.2;
            }
        }));
        QStringList notes;
        const auto msgs = messages(r.p, r.tl, &notes);
        QCOMPARE(msgs.front().role, 0);                                 // SYST:STAT? goes to the instrument
        QVERIFY(notes.join(QLatin1Char(' ')).contains(QStringLiteral("line b is the PC side")));
    }

    void tickKnowsTheDirection() {
        // a binary protocol (no command words), the tap's leads reversed, and Tick's COM1 in the same recording.
        // Tick's direction is never turned round, whatever the timing; it settles the tap's sides.
        Rec r;
        QVERIFY(r.make(true, [](SessionWriter& w, const QString&) {
            double t = 1000;
            for (int i = 0; i < 40; ++i) {
                const QByteArray q = QByteArray::fromHex("02c1") + char(i) + QByteArray::fromHex("5a173c4d");
                const QByteArray a = QByteArray::fromHex("06a0b0") + char(i * 3) + char(i * 7) + QByteArray::fromHex("e1f2");
                w.event(t, QStringLiteral("data"), data(QStringLiteral("com1"), QStringLiteral("out"), q));
                w.event(t + 0.001, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), q));   // reversed
                w.event(t + 0.200, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), a));
                w.event(t + 0.210, QStringLiteral("data"), data(QStringLiteral("com1"), QStringLiteral("in"), a));
                t += 0.205;   // asks again 5 ms after the answer: the old timing rule would have turned COM1 round
            }
        }));
        QStringList notes;
        const auto msgs = messages(r.p, r.tl, &notes);
        int com1Out = 0, tapOut = 0;
        for (const Msg& m : msgs) {
            if (m.role != 0) continue;
            QCOMPARE(uchar(m.bytes[0]), uchar(0x02));                    // only the questions go to the instrument
            (m.link == QLatin1String("COM1") ? com1Out : tapOut)++;
        }
        QCOMPARE(com1Out, 40);
        QCOMPARE(tapOut, 40);
        const QString all = notes.join(QLatin1Char('\n'));
        QVERIFY2(all.contains(QStringLiteral("recorded by COM1")), qPrintable(all));
        QVERIFY(!all.contains(QStringLiteral("COM1:")));                 // nothing is said about turning COM1 round
    }

    void timingAloneIsOnlyMentioned() {
        Rec r;
        QVERIFY(r.make(false, [](SessionWriter& w, const QString&) {
            double t = 1000;
            for (int i = 0; i < 40; ++i) {
                w.event(t, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), QByteArray::fromHex("06a0b0") + char(i)));
                w.event(t + 0.200, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), QByteArray::fromHex("02c1") + char(i)));
                t += 0.205;
            }
        }));
        QStringList notes;
        const auto msgs = messages(r.p, r.tl, &notes);
        QCOMPARE(msgs.front().role, 0);                                 // as wired
        QVERIFY(notes.join(QLatin1Char(' ')).contains(QStringLiteral("may be swapped")));
    }

    void noisyTapIsReported() {
        Rec r;
        QVERIFY(r.make(false, [](SessionWriter& w, const QString&) {
            for (int i = 0; i < 40; ++i)
                w.event(1000 + i * 0.1, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), QByteArray(64, char(0xFF))));
        }));
        QStringList notes;
        messages(r.p, r.tl, &notes);
        QVERIFY(notes.join(QLatin1Char(' ')).contains(QStringLiteral("tap line a: 2560 bytes, all 0xFF: a floating input")));
    }

    void keyframesSkipTelemetry() {
        // a reading polled with a changing argument every time (telemetry) and one real setting change
        Rec r;
        QVERIFY(r.make(false, [](SessionWriter& w, const QString& folder) {
            double t = 1000;
            for (int i = 0; i < 40; ++i) {
                QImage img(32, 24, QImage::Format_RGB32);
                img.fill(QColor::fromHsv(i * 9, 200, 200));
                const QString file = QStringLiteral("frames/cam_%1.jpg").arg(i, 6, 10, QLatin1Char('0'));
                img.save(folder + QLatin1Char('/') + file);
                w.event(t, QStringLiteral("frame"), {{QStringLiteral("src"), QStringLiteral("camera")}, {QStringLiteral("file"), file}, {QStringLiteral("full"), true}});
                w.event(t + 0.1, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), "POS " + QByteArray::number(100 + i) + "\r"));
                w.event(t + 0.2, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), "OK\r"));
                if (i == 10 || i == 30)
                    w.event(t + 0.3, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), "SET INT " + QByteArray::number(i) + "\r"));
                t += 3;
            }
        }));
        const auto keys = keyFrames(r.p, r.tl, messages(r.p, r.tl), {});
        QString all;
        for (const KeyFrame& k : keys) all += k.reasons.join(QLatin1Char(' ')) + QLatin1Char('\n');
        QVERIFY2(all.contains(QStringLiteral("SET INT changed")), qPrintable(all));
        QVERIFY2(!all.contains(QStringLiteral("POS")), qPrintable(all));
        QCOMPARE(keys.size(), size_t(1));
    }

    void commandShape() {
        QVERIFY(commandShaped("REG:SCAN:DATA?\n"));
        QVERIFY(commandShaped("SYST:STAT?"));
        QVERIFY(commandShaped("*IDN?\r"));
        QVERIFY(commandShaped("REG:SLIT:DEP:WAV 860.8,0\n"));
        QVERIFY(!commandShaped("0T calibration,0%T Calibration\n"));
        QVERIFY(!commandShaped("0.137992\n"));
        QVERIFY(!commandShaped("OK\r\n"));
    }
};

QTEST_MAIN(TestNoise)
#include "test_noise.moc"
