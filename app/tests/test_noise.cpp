#include <algorithm>
// What the first real captures taught (2026-11-30): noise is not traffic, 7 data bits with parity are found, the
// sides of a serial tap are decided by content (or by a Tick source of the same bytes), never by timing alone, and
// Tick's own direction is never turned round; key frames leave out telemetry.
#include <functional>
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


// A serial line simulated bit by bit, read by a UART at any rate (start bit, 8 data bits LSB first, stop bit;
// a byte whose stop bit is low is delivered as read, as Linux does without parity checking). Synthetic traffic only.
struct SimLine {
    double T = 19200;
    std::vector<double> start;      // start-bit times of the bytes sent
    std::vector<quint8> byte;
    void send(double t, const QByteArray& b) {
        if (!start.empty()) t = std::max(t, start.back() + 10 / T);
        for (char c : b) start.push_back(t), byte.push_back(quint8(c)), t += 10 / T;
    }
    int level(double t) const {
        auto it = std::upper_bound(start.begin(), start.end(), t);
        if (it == start.begin()) return 1;
        const size_t i = size_t(it - start.begin()) - 1;
        const int k = int((t - start[i]) * T);
        if (k == 0) return 0;
        if (k <= 8) return (byte[i] >> (k - 1)) & 1;
        return 1;
    }
    // the first time >= t at which the line is at level v (scanning in steps of a sixteenth of a bit)
    double next(double t, int v, double until) const {
        const double step = 1 / (16 * T);
        while (t < until) {
            if (level(t) == v) return t;
            if (v == 0) {   // jump over idle stretches straight to the next byte
                auto it = std::upper_bound(start.begin(), start.end(), t);
                if (it != start.begin() && t - *(it - 1) >= 10 / T) {
                    if (it == start.end()) return until;
                    t = std::max(t, *it);
                    continue;
                }
            }
            t += step;
        }
        return until;
    }
    // what a receiver at rate R hears from t0 to t1 (it starts idle at t0)
    QByteArray receive(double R, double t0, double t1) const {
        QByteArray out;
        double t = next(t0, 1, t1);
        while (t < t1) {
            t = next(t, 0, t1);
            if (t >= t1) break;
            if (level(t + 0.5 / R) != 0) { t += 0.5 / R; t = next(t, 1, t1); continue; }
            unsigned x = 0;
            for (int i = 0; i < 8; ++i) x |= unsigned(level(t + (1.5 + i) / R)) << i;
            out += char(x);
            t = next(t + 9.5 / R, 1, t1 + 1);
        }
        return out;
    }
};

struct SimListener : BaudListener {
    const SimLine* line[2];
    double t = 0, rate = 0;
    void setRate(int baud) override { rate = baud; }
    std::vector<QByteArray> poll() override {
        const double t0 = t;
        t += 0.02;
        return {line[0]->receive(rate, t0, t), line[1]->receive(rate, t0, t)};
    }
    double now() override { return t; }
};

// a polling program on a DLE-framed binary link: request, answer 30 ms later, every 250 ms, after `idle` s quiet
static void binaryTraffic(SimLine* pc, SimLine* inst, double idle, double until) {
    quint32 r = 12345;
    auto rnd = [&]() { r = r * 1103515245u + 12345u; return quint8(r >> 16); };
    for (double t = idle; t < until; t += 0.25) {
        const quint8 seq = rnd();
        pc->send(t, QByteArray("\x10\x02", 2) + char(seq) + QByteArray("\x21\x05\x01", 3) + char(seq ^ 0x5A) + QByteArray("\x10\x03", 2));
        QByteArray a("\x10\x02", 2);
        a += char(seq);
        for (int i = 0; i < 16; ++i) a += char(rnd());
        inst->send(t + 0.03, a + QByteArray("\x10\x03", 2));
    }
}

class TestNoise : public QObject {
    Q_OBJECT
private slots:
    void noiseIsNotTraffic() {
        QVERIFY(lookAt(QByteArray(725509, char(0xFF))).noise());                          // FTIR bench I/O socket
        QByteArray pickup;
        for (int i = 0; i < 108; ++i) pickup += i % 9 ? '\0' : char(0xE0);                // Shimadzu, wrong pins
        QVERIFY(lookAt(pickup).noise());
        QCOMPARE(lookAt(QByteArray(20, '\0')).describe(), QStringLiteral("20 bytes, all 0x00"));
        QVERIFY(!lookAt("SYST:STAT?\nREG:SCAN:DATA?\n0.1379,0.1380\n").noise());
        QVERIFY(!lookAt(QByteArray(4, char(0xFF))).noise());                              // too little to say
        QVERIFY(noiseSentence(QStringLiteral("line a"), lookAt(QByteArray(300, char(0xFF)))).contains(QStringLiteral("floating input")));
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

    void autoBaudBinaryAfterIdle() {
        // clean 19200 binary traffic that starts after 6 s of silence: found, the same both times, sure
        SimLine pc, inst;
        binaryTraffic(&pc, &inst, 6, 300);
        SimListener l;
        l.line[0] = &pc, l.line[1] = &inst;
        const BaudGuess g = guessBaudCheckedWith(l, {QStringLiteral("a"), QStringLiteral("b")}, 1.0);
        QCOMPARE(g.baud, 19200);
        QVERIFY(g.sure);
        QVERIFY2(g.sentence.contains(QStringLiteral("binary")), qPrintable(g.sentence));
        // the same with 4 s gaps in the traffic
        SimLine pc2, inst2;
        for (double t0 = 2; t0 < 300; t0 += 6) binaryTraffic(&pc2, &inst2, t0, t0 + 2);
        SimListener l2;
        l2.line[0] = &pc2, l2.line[1] = &inst2;
        const BaudGuess g2 = guessBaudCheckedWith(l2, {QStringLiteral("a"), QStringLiteral("b")}, 1.0);
        QCOMPARE(g2.baud, 19200);
        // and a silent line: nothing to find, said so
        SimLine q1, q2;
        SimListener l3;
        l3.line[0] = &q1, l3.line[1] = &q2;
        const BaudGuess g3 = guessBaudCheckedWith(l3, {QStringLiteral("a"), QStringLiteral("b")}, 0.5);
        QCOMPARE(g3.baud, 0);
        QVERIFY(g3.sentence.startsWith(QStringLiteral("Nothing arrived")));
    }

    void autoBaudText() {
        // 9600 text after a quiet start: still the text rule
        SimLine pc, inst;
        pc.T = inst.T = 9600;
        for (double t = 3; t < 300; t += 0.3) {
            pc.send(t, "MEAS?\r\n");
            inst.send(t + 0.02, "M 0.1234 V\r\n");
        }
        SimListener l;
        l.line[0] = &pc, l.line[1] = &inst;
        const BaudGuess g = guessBaudCheckedWith(l, {QStringLiteral("a"), QStringLiteral("b")}, 1.0);
        QCOMPARE(g.baud, 9600);
        QVERIFY(g.sure);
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

    // short polls about twice a second, each answered 5 ms later with more; pc = the line that polls
    static void polls(SessionWriter& w, const QString& pc, int question, int answer, double pause = 0.5) {
        const QString inst = pc == QLatin1String("a") ? QStringLiteral("b") : QStringLiteral("a");
        double t = 1000;
        for (int i = 0; i < 60; ++i) {
            w.event(t, QStringLiteral("data"), data(QStringLiteral("tap"), pc, QByteArray::fromHex("a5200101") + QByteArray(question - 4, char(0x81))));
            w.event(t + 0.005, QStringLiteral("data"), data(QStringLiteral("tap"), inst, QByteArray::fromHex("1953") + char(i) + QByteArray(answer - 3, char(0x92))));
            t += pause;
        }
    }

    void pollingIsOnlySuggested() {   // the timing never turns a recording round: an upload with short receipts looks the same
        for (const QString& pc : {QStringLiteral("a"), QStringLiteral("b")}) {
            Rec r;
            QVERIFY(r.make(false, [&](SessionWriter& w, const QString&) { polls(w, pc, 5, 26); }));
            QStringList notes;
            const auto msgs = messages(r.p, r.tl, &notes);
            QCOMPARE(msgs.front().role, pc == QLatin1String("a") ? 0 : 1);   // a = PC, as wired
            const QString all = notes.join(QLatin1Char('\n'));
            QCOMPARE(all.contains(QStringLiteral("relabel REC --swap")), pc == QLatin1String("b"));
        }
    }

    void receiptsOfAnUploadNeverTurnIt() {   // the PC (a) sends blocks, each after the instrument's short receipt
        Rec r;
        QVERIFY(r.make(false, [&](SessionWriter& w, const QString&) {
            for (int i = 0; i < 40; ++i) {
                w.event(1000 + i * 0.5, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), QByteArray::fromHex("06000000")));
                w.event(1000.005 + i * 0.5, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), QByteArray(64, char(0x90 + i % 7))));
            }
        }));
        const auto msgs = messages(r.p, r.tl);
        QCOMPARE(msgs.front().role, 1);
        const QJsonObject l = stats(r.p, r.tl, msgs).value(QStringLiteral("links")).toArray().at(0).toObject();
        QCOMPARE(l.value(QStringLiteral("bytes_to_instrument")).toInt(), 40 * 64);
    }

    void oneBigBlockIsNoEvidence() {   // status reports with a one-byte receipt, and one long block the other way
        Rec r;
        QVERIFY(r.make(false, [&](SessionWriter& w, const QString&) {
            for (int i = 0; i < 40; ++i) {
                w.event(1000 + i, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), QByteArray::fromHex("1953000000009201")));
                w.event(1000.005 + i, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), QByteArray(1, char(6))));
            }
            w.event(1050, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("a"), QByteArray(1024, char(0x81))));
        }));
        QCOMPARE(messages(r.p, r.tl).front().role, 1);
    }

    void unclearPollingStaysAsWired() {
        const std::vector<std::function<void(SessionWriter&)>> unclear = {
            [](SessionWriter& w) { polls(w, QStringLiteral("b"), 12, 14); },          // about equally much
            [](SessionWriter& w) { polls(w, QStringLiteral("b"), 26, 5); },           // the first to speak sends more: data and its receipt
            [](SessionWriter& w) { polls(w, QStringLiteral("b"), 5, 26, 0.15); },     // no real pauses
            [](SessionWriter& w) {                                                    // one side only
                for (int i = 0; i < 60; ++i)
                    w.event(1000 + i * 0.5, QStringLiteral("data"), data(QStringLiteral("tap"), QStringLiteral("b"), QByteArray::fromHex("a520010181")));
            },
            [](SessionWriter& w) {                                                    // both speak first, in turn
                for (int i = 0; i < 80; ++i) {
                    const bool odd = i % 2;
                    w.event(1000 + i * 0.5, QStringLiteral("data"), data(QStringLiteral("tap"), odd ? QStringLiteral("a") : QStringLiteral("b"), QByteArray::fromHex("a520010181")));
                    w.event(1000.005 + i * 0.5, QStringLiteral("data"), data(QStringLiteral("tap"), odd ? QStringLiteral("b") : QStringLiteral("a"), QByteArray(26, char(0x92))));
                }
            }};
        for (size_t k = 0; k < unclear.size(); ++k) {
            Rec r;
            QVERIFY(r.make(false, [&](SessionWriter& w, const QString&) { unclear[k](w); }));
            QStringList notes;
            const auto msgs = messages(r.p, r.tl, &notes);
            QCOMPARE(msgs.front().role, 1);                                 // line b, as wired
            QVERIFY2(!notes.join(QLatin1Char('\n')).contains(QStringLiteral("is the PC side")), qPrintable(QStringLiteral("case %1: ").arg(k) + notes.join(QLatin1Char('\n'))));
        }
    }

    void namesSayWhichLineIsThePc() {
        QCOMPARE(pcByNames(QStringLiteral("Instrument"), QStringLiteral("PC")), 1);
        QCOMPARE(pcByNames(QStringLiteral("PC"), QStringLiteral("Meter")), 0);
        QCOMPARE(pcByNames(QStringLiteral("Left"), QStringLiteral("Right")), -1);
        QCOMPARE(pcByNames(QStringLiteral("To instrument"), QStringLiteral("To PC")), -1);   // where the bytes go: as wired
        QCOMPARE(pcByNames(QStringLiteral("computer "), QStringLiteral("Pump")), 0);
        const QJsonObject names{{QStringLiteral("a"), QStringLiteral("Instrument")}, {QStringLiteral("b"), QStringLiteral("PC")}};
        QVERIFY(pcIsLineB({{QStringLiteral("kind"), QStringLiteral("serial-tap")}, {QStringLiteral("names"), names}}));
        QVERIFY(!pcIsLineB({{QStringLiteral("kind"), QStringLiteral("serial-tap")}, {QStringLiteral("names"), names}, {QStringLiteral("pc"), QStringLiteral("a")}}));
        QVERIFY(!pcIsLineB({{QStringLiteral("kind"), QStringLiteral("ethernet")}, {QStringLiteral("names"), names}}));
        QVERIFY(!pcIsLineB({}));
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
