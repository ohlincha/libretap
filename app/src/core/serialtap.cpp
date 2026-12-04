#include "serialtap.h"

#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileInfo>
#include <QJsonArray>
#include <QSerialPort>

#include <algorithm>

#include "session.h"
#include "util.h"

namespace lt {

QString LineFormat::text() const { return QStringLiteral("%1%2%3").arg(bits).arg(QLatin1Char(parity)).arg(stop); }

bool LineFormat::parse(const QString& t, LineFormat* out) {
    const QString s = t.trimmed().toUpper();
    if (s.size() != 3 || !QStringLiteral("5678").contains(s[0]) || !QStringLiteral("NEO").contains(s[1]) ||
        !QStringLiteral("12").contains(s[2]))
        return false;
    out->bits = s[0].digitValue();
    out->parity = s[1].toLatin1();
    out->stop = s[2].digitValue();
    return true;
}

double LineFormat::byteSeconds() const {
    return (1 + bits + (parity == 'N' ? 0 : 1) + stop) / double(std::max(1, baud));
}

static bool configure(QSerialPort* p, const LineFormat& f) {
    bool ok = p->setBaudRate(f.baud);
    ok &= p->setDataBits(QSerialPort::DataBits(f.bits));
    ok &= p->setParity(f.parity == 'E' ? QSerialPort::EvenParity : f.parity == 'O' ? QSerialPort::OddParity : QSerialPort::NoParity);
    ok &= p->setStopBits(f.stop == 2 ? QSerialPort::TwoStop : QSerialPort::OneStop);
    ok &= p->setFlowControl(QSerialPort::NoFlowControl);
    return ok;
}

// Read-only, no flow control, nothing written.
static std::unique_ptr<QSerialPort> openListening(const QString& path, const LineFormat& f, QString* error) {
    auto p = std::make_unique<QSerialPort>();
    p->setPortName(path);
    if (!p->open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("cannot open %1: %2").arg(path, p->errorString());
        return nullptr;
    }
    if (!configure(p.get(), f)) {
        if (error) *error = QStringLiteral("%1 does not accept %2 baud %3").arg(path).arg(f.baud).arg(f.text());
        return nullptr;
    }
    p->clear(QSerialPort::Input);
    return p;
}

SerialTapSource::SerialTapSource(const TapConfig& c, QObject* parent) : Source(parent), c_(c), chunker_(c.gapMs / 1000.0) {
    poll_.setInterval(5);
    connect(&poll_, &QTimer::timeout, this, [this] { write(chunker_.poll(wallNow())); });
}

SerialTapSource::~SerialTapSource() { closeLines(); }

QString SerialTapSource::label() const {
    return QStringLiteral("Serial tap %1 baud %2").arg(c_.line.baud).arg(c_.line.text());
}

QJsonObject SerialTapSource::describe() const {
    return {{QStringLiteral("id"), id()},
            {QStringLiteral("kind"), kind()},
            {QStringLiteral("label"), label()},
            {QStringLiteral("names"), QJsonObject{{QStringLiteral("a"), c_.nameA}, {QStringLiteral("b"), c_.nameB}}},
            {QStringLiteral("ports"), QJsonObject{{QStringLiteral("a"), c_.portA}, {QStringLiteral("b"), c_.portB}}},
            {QStringLiteral("baud"), c_.line.baud},
            {QStringLiteral("format"), c_.line.text()},
            {QStringLiteral("gap_ms"), c_.gapMs},
            {QStringLiteral("raw"), QJsonObject{{QStringLiteral("a"), QStringLiteral("raw/a.bin")}, {QStringLiteral("b"), QStringLiteral("raw/b.bin")}}}};
}

bool SerialTapSource::openLines(QString* error) {
    if (c_.portA.isEmpty() || c_.portB.isEmpty()) {
        if (error) *error = QStringLiteral("the serial tap needs two ports (PC side and instrument side)");
        return false;
    }
    if (c_.portA == c_.portB) {
        if (error) *error = QStringLiteral("the PC side and the instrument side are the same port (%1)").arg(c_.portA);
        return false;
    }
    const QString paths[2] = {c_.portA, c_.portB};
    for (int d = 0; d < 2; ++d) {
        port_[d] = openListening(paths[d], c_.line, error);
        if (!port_[d]) {
            closeLines();
            return false;
        }
        QSerialPort* p = port_[d].get();
        connect(p, &QSerialPort::readyRead, this, [this, d, p] { bytesIn(d, p->readAll()); });
        connect(p, &QSerialPort::errorOccurred, this, [this, d, p](QSerialPort::SerialPortError e) {
            if (e == QSerialPort::ResourceError)   // unplugged
                emit problem(QStringLiteral("%1 side (%2) stopped working: %3").arg(d ? c_.nameB : c_.nameA, p->portName(), p->errorString()));
        });
    }
    return true;
}

void SerialTapSource::closeLines() {
    for (auto& p : port_)
        if (p) {
            p->disconnect(this);
            p->close();
            p.reset();
        }
}

bool SerialTapSource::start(SessionWriter* writer, QString* error) {
    w_ = writer;
    chunker_ = Chunker(c_.gapMs / 1000.0);
    bytes_[0] = bytes_[1] = 0;
    chunks_ = 0;
    impossible_[0] = impossible_[1] = 0;
    impossibleSaid_[0] = impossibleSaid_[1] = 0;
    seen_[0].clear(), seen_[1].clear();
    noiseSaid_[0] = noiseSaid_[1] = false;
    if (!openLines(error)) return false;
    lastIn_[0] = lastIn_[1] = wallNow();   // the input was cleared when the ports opened
    budget_[0] = budget_[1] = 512;
    static const char* const names[2] = {"raw/a.bin", "raw/b.bin"};
    for (int d = 0; d < 2; ++d) {
        raw_[d].setFileName(w_->path(QLatin1String(names[d])));
        raw_[d].open(QIODevice::WriteOnly | QIODevice::Append);
    }
    const double now = wallNow();
    w_->event(now, QStringLiteral("config"), {{QStringLiteral("src"), id()}, {QStringLiteral("baud"), c_.line.baud},
                                              {QStringLiteral("bits"), c_.line.bits}, {QStringLiteral("parity"), QString(QLatin1Char(c_.line.parity))},
                                              {QStringLiteral("stop"), c_.line.stop}});
    for (const QString& p : {c_.portA, c_.portB})
        if (const QString h = latencyHint(p); !h.isEmpty())
            emit recorded(w_->event(now, QStringLiteral("status"), {{QStringLiteral("text"), h}}));
    poll_.start();
    return true;
}

void SerialTapSource::checkNoise(int dir, const QByteArray& in, double now) {
    if (noiseSaid_[dir] || seen_[dir].size() >= 65536) return;
    seen_[dir] += in.left(65536 - seen_[dir].size());
    if (seen_[dir].size() < 256) return;
    const ByteLook l = lookAt(seen_[dir]);
    if (!l.noise()) {
        if (seen_[dir].size() >= 4096) noiseSaid_[dir] = true, seen_[dir].clear();   // plainly traffic: stop looking
        return;
    }
    noiseSaid_[dir] = true;
    emit recorded(w_->event(now, QStringLiteral("status"),
                            {{QStringLiteral("text"), noiseSentence(QStringLiteral("line %1 (%2 side)").arg(dir ? QLatin1Char('b') : QLatin1Char('a'))
                                                                        .arg(dir ? c_.nameB : c_.nameA), l)},
                             {QStringLiteral("problem"), QStringLiteral("noise")}, {QStringLiteral("line"), dir ? QStringLiteral("b") : QStringLiteral("a")}}));
}

void SerialTapSource::bytesIn(int dir, const QByteArray& in) {
    if (!w_ || in.isEmpty()) return;
    QByteArray data = in;
    const double now = wallNow();
    checkNoise(dir, in, now);
    if (c_.line.baud > 0) {
        // a running budget of what the wire can have carried (25 % extra for timing jitter), never more than a
        // tty buffer (4 kB) plus one second of the line: bytes beyond it cannot have come over the line.  A burst
        // after a quiet spell can still slip through up to that much; it is reported when the rest is set aside.
        const double rate = 1.0 / c_.line.byteSeconds();
        double& budget = budget_[dir];
        budget = std::min(4096 + 1.25 * rate, budget + 1.25 * rate * std::max(0.0, now - lastIn_[dir]));
        const int allowed = int(budget);
        budget = std::max(0.0, budget - data.size());
        if (data.size() > allowed) {
            const QByteArray extra = data.mid(allowed);
            data.truncate(allowed);
            if (!quarantine_[dir].isOpen()) {
                quarantine_[dir].setFileName(w_->path(QLatin1String(dir ? "raw/impossible_b.bin" : "raw/impossible_a.bin")));
                quarantine_[dir].open(QIODevice::WriteOnly | QIODevice::Append);
            }
            quarantine_[dir].write(extra);
            impossible_[dir] += extra.size();
            if (now - impossibleSaid_[dir] > 5) {
                impossibleSaid_[dir] = now;
                // a floating input (all 0xFF or 0x00) also comes faster than the line: say which it is
                const bool floating = lookAt(extra).noise();
                emit recorded(w_->event(now, QStringLiteral("status"),
                    {{QStringLiteral("text"), QStringLiteral("%1 bytes on the %2 side arrived faster than %3 baud can carry them: not "
                                                              "real traffic (%5), set aside in %4 and left out")
                                                  .arg(extra.size()).arg(dir ? c_.nameB : c_.nameA).arg(c_.line.baud)
                                                  .arg(dir ? QStringLiteral("raw/impossible_b.bin") : QStringLiteral("raw/impossible_a.bin"),
                                                       floating ? QStringLiteral("%1, i.e. a floating input or pickup: check the lead "
                                                                                 "and the pinout").arg(lookAt(extra).describe())
                                                                : QStringLiteral("a driver or adapter fault"))}}));
            }
        }
        lastIn_[dir] = now;
        if (data.isEmpty()) return;
    }
    raw_[dir].write(data);
    raw_[dir].flush();
    bytes_[dir] += data.size();
    write(chunker_.feed(dir, data, wallNow()));
}

void SerialTapSource::write(const std::vector<Chunk>& chunks) {
    for (const Chunk& c : chunks) {
        ++chunks_;
        emit recorded(w_->event(c.t, QStringLiteral("data"),
                                {{QStringLiteral("src"), id()},
                                 {QStringLiteral("dir"), c.dir ? QStringLiteral("b") : QStringLiteral("a")},
                                 {QStringLiteral("hex"), QString::fromLatin1(c.data.toHex())},
                                 {QStringLiteral("end"), c.end}}));
    }
}

void SerialTapSource::flush() {
    if (w_) write(chunker_.flush());
}

void SerialTapSource::stop() {
    poll_.stop();
    if (w_) {
        // bytes still in the ports' buffers
        for (int d = 0; d < 2; ++d)
            if (port_[d] && port_[d]->bytesAvailable()) bytesIn(d, port_[d]->readAll());
        flush();
    }
    closeLines();
    for (QFile& f : raw_) f.close();
    for (int d = 0; d < 2; ++d)
        if (impossible_[d] && w_)
            emit recorded(w_->event(wallNow(), QStringLiteral("status"),
                {{QStringLiteral("text"), QStringLiteral("in all, %1 impossible bytes on the %2 side were left out (raw/impossible_%3.bin)")
                                              .arg(impossible_[d]).arg(d ? c_.nameB : c_.nameA).arg(d ? QLatin1Char('b') : QLatin1Char('a'))}}));
    for (QFile& f : quarantine_) f.close();
    w_ = nullptr;
}

QJsonObject SerialTapSource::stats() const {
    return {{QStringLiteral("bytes_a"), double(bytes_[0])}, {QStringLiteral("bytes_b"), double(bytes_[1])},
            {QStringLiteral("chunks"), chunks_}};
}

QString latencyHint(const QString& port) {
#ifdef __linux__
    const QString dev = QFileInfo(QFileInfo(port).canonicalFilePath()).fileName();
    QFile f(QStringLiteral("/sys/bus/usb-serial/devices/%1/latency_timer").arg(dev));
    if (dev.isEmpty() || !f.open(QIODevice::ReadOnly)) return {};
    const int ms = f.readAll().trimmed().toInt();
    if (ms > 1)
        return QStringLiteral("%1: latency timer %2 ms. For exact timing run: echo 1 | sudo tee %3")
            .arg(dev).arg(ms).arg(f.fileName());
#else
    (void)port;
#endif
    return {};
}

const std::vector<int>& commonBauds() {
    static const std::vector<int> b{300, 600, 1200, 2400, 4800, 9600, 19200, 38400, 57600, 115200};
    return b;
}

QJsonObject BaudGuess::toJson() const {
    QJsonArray r;
    for (const Row& x : rows)
        r.append(QJsonObject{{QStringLiteral("baud"), x.baud}, {QStringLiteral("bytes"), double(x.bytes)},
                             {QStringLiteral("text_fraction"), x.text}, {QStringLiteral("noise"), x.look.noise()},
                             {QStringLiteral("format"), x.look.format()}, {QStringLiteral("sample"), textView(x.sample)}});
    QJsonArray ld;
    for (const Lead& l : leads)
        ld.append(QJsonObject{{QStringLiteral("line"), l.name}, {QStringLiteral("port"), l.port},
                              {QStringLiteral("bytes"), double(l.bytes)}, {QStringLiteral("noise"), l.look.noise()},
                              {QStringLiteral("format"), l.bytes ? l.look.format() : QString()}});
    return {{QStringLiteral("baud"), baud}, {QStringLiteral("sure"), sure}, {QStringLiteral("noise"), noise},
            {QStringLiteral("format"), format}, {QStringLiteral("confidence"), confidence},
            {QStringLiteral("sentence"), sentence}, {QStringLiteral("rates"), r},
            {QStringLiteral("leads"), ld}, {QStringLiteral("leads_sentence"), leadSentence}};
}

// Binary traffic (no rate reads as text): the fastest rate whose bytes are clean (few 0x00/0xFF-like values) while
// the next faster rate that heard anything is clearly worse (or noise). nullptr when there is no such step.
static const BaudGuess::Row* binaryRate(const BaudGuess& g) {
    const BaudGuess::Row* found = nullptr;
    for (size_t i = 0; i < g.rows.size(); ++i) {
        const BaudGuess::Row& r = g.rows[i];
        if (r.bytes < 32 || r.look.noise() || r.look.glitch > 0.25) continue;
        const BaudGuess::Row* next = nullptr;
        for (size_t j = i + 1; j < g.rows.size() && !next; ++j)
            if (g.rows[j].bytes >= 8) next = &g.rows[j];
        if (next && (next->look.noise() || next->look.glitch >= r.look.glitch + 0.15) && next->bytes > r.bytes) found = &r;
    }
    return found;
}

void judgeBaud(BaudGuess* g) {
    const BaudGuess::Row* best = nullptr;
    qint64 noiseBytes = 0, anyBytes = 0;
    const BaudGuess::Row* loudestNoise = nullptr;
    for (const auto& r : g->rows) {
        anyBytes += r.bytes;
        if (r.look.noise()) {
            noiseBytes += r.bytes;
            if (!loudestNoise || r.bytes > loudestNoise->bytes) loudestNoise = &r;
            continue;
        }
        if (r.bytes < 8) continue;
        if (!best || r.look.score() > best->look.score() || (r.look.score() == best->look.score() && r.bytes > best->bytes)) best = &r;
    }
    g->baud = 0, g->sure = false, g->noise = false, g->confidence = 0, g->format = QStringLiteral("8N1");
    if (best && best->look.score() > 0.9) {
        g->baud = best->baud;
        g->sure = true;
        g->format = best->look.format();
        g->confidence = best->look.score();
        g->sentence = best->look.parity
                          ? QStringLiteral("The link talks at %1 baud, %2: 7 data bits with %3 parity (readable text in the 7 bits, "
                                           "the 8th bit is the parity; confidence %4 %).")
                                .arg(g->baud).arg(g->format, best->look.parity == 'O' ? QStringLiteral("odd") : QStringLiteral("even"))
                                .arg(int(g->confidence * 100))
                          : QStringLiteral("The link talks at %1 baud (readable text, 8N1; confidence %2 %).").arg(g->baud).arg(int(g->confidence * 100));
    } else if (const BaudGuess::Row* bin = binaryRate(*g)) {
        // binary traffic: read too fast, every byte falls apart into 0x00/0xF0/0xFE-like pieces; read at the right
        // speed or slower the bytes look alike. The right speed is the fastest one before that change.
        g->baud = bin->baud;
        g->sure = true;
        g->confidence = 1 - bin->look.glitch;
        g->sentence = QStringLiteral("The link talks at %1 baud (binary data, 8N1: the fastest speed at which the bytes are not "
                                     "broken up; confidence %2 %).").arg(g->baud).arg(int(g->confidence * 100));
    } else if (best) {
        g->baud = best->baud;
        g->confidence = best->look.score();
        g->sentence = QStringLiteral("No clear text at any speed: the protocol may be binary. %1 baud is the best guess (confidence "
                                     "%2 %); check the vendor software's settings if you can.").arg(g->baud).arg(int(g->confidence * 100));
    } else if (loudestNoise) {
        g->noise = true;
        g->sentence = QStringLiteral("Only noise arrived (at %1 baud: %2): a floating input or electrical pickup, not traffic, so "
                                     "there is no speed to find. Check that the leads are connected and that these pins carry "
                                     "RS-232 (a quiet RS-232 line that is wired right gives 0 bytes).")
                          .arg(loudestNoise->baud).arg(loudestNoise->look.describe());
    } else {
        g->sentence = QStringLiteral("Nothing arrived. Let the vendor software talk to the instrument while the speed is being found.");
    }
}

BaudGuess guessBaudCheckedWith(BaudListener& l, const QStringList& ports, double seconds, const std::function<void(int)>& progress) {
    BaudGuess g = guessBaudWith(l, ports, seconds, progress);
    if (g.sure || !g.baud) return g;
    const BaudGuess again = guessBaudWith(l, ports, seconds, progress);
    if (again.baud == g.baud) return g;
    BaudGuess none = again;
    none.baud = 0;
    none.confidence = 0;
    none.sentence = again.baud ? QStringLiteral("No consistent rate: the first listen pointed at %1 baud, the second at %2. That is "
                                                "what noise or pickup does; real traffic gives the same rate every time. Check the "
                                                "wiring, then run LibreTapCLI guess while the vendor software talks.")
                                     .arg(g.baud).arg(again.baud)
                               : QStringLiteral("No consistent rate: %1 baud the first time, nothing usable the second (%2)")
                                     .arg(g.baud).arg(again.sentence);
    return none;
}

// Fills g.leads from the per-port bytes of the rate that was judged (or, when none was, the loudest rate), and
// writes a line per lead when they do not agree - one lead carrying only noise or nothing is a wiring or pinout
// problem on that lead alone, which the combined verdict cannot say.
static void describeLeads(BaudGuess* g, const QStringList& ports, const std::vector<std::vector<QByteArray>>& perRate) {
    if (perRate.empty() || g->rows.size() != perRate.size()) return;
    size_t pick = 0;
    bool found = false;
    for (size_t i = 0; i < g->rows.size(); ++i) {
        if (g->baud && g->rows[i].baud == g->baud) { pick = i, found = true; break; }
    }
    if (!found)   // no rate judged: look at where most bytes arrived, which is where the trouble shows
        for (size_t i = 0; i < g->rows.size(); ++i)
            if (g->rows[i].bytes > g->rows[pick].bytes) pick = i;

    const std::vector<QByteArray>& each = perRate[pick];
    QStringList lines;
    bool anyGood = false, anyBad = false;
    for (size_t i = 0; i < each.size(); ++i) {
        BaudGuess::Lead lead;
        lead.port = i < size_t(ports.size()) ? ports[int(i)] : QString();
        lead.name = QStringLiteral("line %1").arg(QChar('a' + int(i)));
        lead.bytes = each[i].size();
        lead.look = lookAt(each[i]);
        const bool bad = lead.bytes == 0 || lead.look.noise();
        bad ? anyBad = true : anyGood = true;
        if (lead.bytes == 0)
            lines << QStringLiteral("%1 (%2): nothing arrived - either a quiet line or a pin that carries no RS-232.")
                         .arg(lead.name, lead.port);
        else if (lead.look.noise())
            lines << noiseSentence(lead.name + " (" + lead.port + ")", lead.look);
        else
            lines << QStringLiteral("%1 (%2): %3 bytes, %4, looks like traffic.")
                         .arg(lead.name, lead.port).arg(lead.bytes).arg(lead.look.format());
        g->leads.push_back(lead);
    }
    // Worth saying when any lead is silent or noisy: either the leads disagree (one pin right, one wrong) or
    // neither carries traffic. When both look like traffic the combined verdict already says it.
    (void)anyGood;
    if (lines.size() > 1 && anyBad) g->leadSentence = lines.join(QStringLiteral(" "));
}

namespace {
class PortListener : public BaudListener {
public:
    std::vector<std::unique_ptr<QSerialPort>> open;
    LineFormat f;
    QElapsedTimer clock;
    PortListener() { clock.start(); }
    void setRate(int baud) override {
        f.baud = baud;
        for (auto& p : open) {
            configure(p.get(), f);
            p->clear(QSerialPort::Input);
        }
    }
    std::vector<QByteArray> poll() override {
        QEventLoop loop;
        QTimer::singleShot(20, &loop, &QEventLoop::quit);
        loop.exec();
        std::vector<QByteArray> got;
        for (auto& p : open) got.push_back(p->readAll());
        return got;
    }
    double now() override { return clock.elapsed() / 1000.0; }
};
}  // namespace

BaudGuess guessBaudWith(BaudListener& l, const QStringList& ports, double seconds, const std::function<void(int)>& progress) {
    BaudGuess g;
    const std::vector<int>& rates = commonBauds();
    std::vector<std::vector<QByteArray>> perRate;   // [rate][port]: kept so each lead can be judged on its own
    // wait for the line to wake up (as long as a sweep would take): a quiet start says nothing about the speed
    if (progress) progress(rates.front());
    l.setRate(rates.front());
    bool woke = false;
    for (const double end = l.now() + seconds * rates.size(); l.now() < end && !woke;)
        for (const QByteArray& b : l.poll()) woke = woke || !b.isEmpty();
    if (!woke) {
        for (int b : rates) g.rows.push_back({b, 0, 0, {}, lookAt({})});
        judgeBaud(&g);
        return g;
    }
    for (int b : rates) {
        if (progress) progress(b);
        l.setRate(b);
        QByteArray data;
        std::vector<QByteArray> each(size_t(ports.size()));
        const double start = l.now();
        double active = 0, last = l.now(), lastByte = -1e9;
        while (active < seconds && l.now() - start < 3 * seconds) {
            const std::vector<QByteArray> got = l.poll();
            const double t = l.now();
            bool any = false;
            for (size_t i = 0; i < got.size() && i < each.size(); ++i) {
                data += got[i];
                each[i] += got[i];
                any = any || !got[i].isEmpty();
            }
            if (any) lastByte = t;
            if (t - lastByte < 0.3) active += t - last;   // gaps longer than 0.3 s do not count
            last = t;
        }
        const ByteLook look = lookAt(data);
        g.rows.push_back({b, data.size(), look.parity ? look.text7 : look.text, data.left(40), look});
        perRate.push_back(std::move(each));
    }
    judgeBaud(&g);
    describeLeads(&g, ports, perRate);
    return g;
}

static std::unique_ptr<PortListener> openListener(const QStringList& ports, BaudGuess* g) {
    auto l = std::make_unique<PortListener>();
    QString err;
    for (const QString& p : ports) {
        auto sp = openListening(p, l->f, &err);
        if (!sp) {
            g->sentence = err;
            return nullptr;
        }
        l->open.push_back(std::move(sp));
    }
    return l;
}

BaudGuess guessBaud(const QStringList& ports, double seconds, const std::function<void(int)>& progress) {
    BaudGuess g;
    auto l = openListener(ports, &g);
    return l ? guessBaudWith(*l, ports, seconds, progress) : g;
}

BaudGuess guessBaudChecked(const QStringList& ports, double seconds, const std::function<void(int)>& progress) {
    BaudGuess g;
    auto l = openListener(ports, &g);
    return l ? guessBaudCheckedWith(*l, ports, seconds, progress) : g;
}

}  // namespace lt
