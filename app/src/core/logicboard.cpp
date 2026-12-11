#include "logicboard.h"

#include <QEventLoop>
#include <QSerialPort>
#include <QtEndian>

#include <cmath>

#include "util.h"

namespace lt {

namespace {
constexpr int kIdentifyMs = 2000;
constexpr int kArmMs = 1500;
// The board's firmware checks for a finished capture only every ~2 s (LED blink loop), so every capture,
// triggered or not, reports about 2.1 s after it was armed (measured on the real board).
constexpr int kAutoMs = 2600;         // Auto: no edge by the time the board would have reported → capture at once
constexpr int kImmediateMs = 3000;    // an immediate capture that does not fire: try CH8's other level
constexpr int kQuietMs = 80;          // after stopping the board: this long without bytes
constexpr int kStallMs = 3000;        // receiving: no bytes this long → give up
}  // namespace

LogicBoard::LogicBoard(QObject* parent) : QObject(parent) {
    timer_.setSingleShot(true);
    connect(&timer_, &QTimer::timeout, this, &LogicBoard::onTimer);
}

LogicBoard::~LogicBoard() { close(); }

QString LogicBoard::describe() const {
    if (sim_) return QStringLiteral("Simulated logic analyser board");
    QString p = port_.section(QLatin1Char('/'), -1);
    return QStringLiteral("Logic analyser board on %1 (%2)").arg(p, freqText(double(info_.frequency)));
}

bool LogicBoard::open(const QString& port, QString* error) {
    close();
    if (port == QLatin1String("sim")) {
        openDevice(new SimulatedLogicDevice, port, true);
        return true;
    }
    auto* sp = new QSerialPort;
    sp->setPortName(port);
    sp->setBaudRate(115200);
    if (!sp->open(QIODevice::ReadWrite)) {
        if (error) *error = QStringLiteral("cannot open %1: %2").arg(port, sp->errorString());
        delete sp;
        return false;
    }
    sp->setDataTerminalReady(true);
    sp->setRequestToSend(true);
    openDevice(sp, port, false);
    return true;
}

void LogicBoard::openDevice(QIODevice* dev, const QString& port, bool simulated) {
    close();
    dev_ = dev;
    dev_->setParent(this);
    if (!dev_->isOpen()) dev_->open(QIODevice::ReadWrite);
    port_ = port;
    sim_ = simulated;
    info_ = LogicBoardInfo();
    connect(dev_, &QIODevice::readyRead, this, &LogicBoard::onReadyRead);
    if (auto* sp = qobject_cast<QSerialPort*>(dev_))
        connect(sp, &QSerialPort::errorOccurred, this, [this](QSerialPort::SerialPortError e) {
            if (e == QSerialPort::ResourceError) fail(QStringLiteral("The board was unplugged."));
        });
    // a board left waiting for a trigger by an earlier program: stop it, wait until it is quiet, then ask
    rx_.clear();
    st_ = St::Identifying;
    idLines_ = -1;   // -1: still draining
    send(QByteArray(1, char(0xFF)));
    since_.start();
    timer_.start(kQuietMs);
}

void LogicBoard::close() {
    timer_.stop();
    if (dev_) {
        if (st_ == St::Waiting || st_ == St::Arming) send(QByteArray(1, char(0xFF)));
        disconnect(dev_, nullptr, this, nullptr);
        if (auto* sp = qobject_cast<QSerialPort*>(dev_)) sp->flush();
        dev_->close();
        dev_->deleteLater();
        dev_ = nullptr;
    }
    st_ = St::Closed;
}

void LogicBoard::send(const QByteArray& b) {
    if (dev_) dev_->write(b);
}

bool LogicBoard::acquire(const LogicSettings& s, const QStringList& names, quint8 enabled) {
    if (st_ != St::Idle) return false;
    settings_ = s;
    names_ = names;
    enabled_ = enabled;
    cancelAsked_ = false;
    levelTries_ = 0;
    arm(s.mode == LogicMode::Now);
    return true;
}

void LogicBoard::arm(bool immediate) {
    immediate_ = immediate;
    req_ = logicRequestFor(settings_, info_, immediate, level_);
    rx_.clear();
    if (dev_) dev_->readAll();
    st_ = St::Arming;
    send(logicPacket(logicRequestBody(req_)));
    since_.start();
    timer_.start(kArmMs);
}

void LogicBoard::cancel() {
    switch (st_) {
    case St::Arming:
    case St::Receiving: cancelAsked_ = true; break;   // after the board answers / finishes sending
    case St::Waiting: abortThen(After::Cancelled); break;
    case St::Draining: after_ = After::Cancelled; break;
    default: break;
    }
}

void LogicBoard::abortThen(After a) {
    send(QByteArray(1, char(0xFF)));
    after_ = a;
    st_ = St::Draining;
    rx_.clear();
    timer_.start(kQuietMs);
}

void LogicBoard::fail(const QString& text) {
    timer_.stop();
    if (st_ == St::Closed) return;
    const bool wasBusy = st_ == St::Arming || st_ == St::Waiting || st_ == St::Receiving;
    if (wasBusy) send(QByteArray(1, char(0xFF)));
    st_ = dev_ && info_.complete() ? St::Idle : St::Closed;
    if (text.contains(QLatin1String("unplugged"))) {
        st_ = St::Closed;
        QTimer::singleShot(0, this, [this] { close(); });
    }
    emit failed(text);
}

void LogicBoard::onTimer() {
    switch (st_) {
    case St::Identifying:
        if (idLines_ < 0) {   // quiet now: ask who it is
            rx_.clear();
            if (dev_) dev_->readAll();
            idLines_ = 0;
            send(logicPacket(QByteArray(1, '\0')));
            timer_.start(kIdentifyMs);
            return;
        }
        st_ = St::Closed;
        emit failed(QStringLiteral("No logic analyser answered on %1.").arg(port_));
        return;
    case St::Arming: fail(QStringLiteral("The board did not accept the capture.")); return;
    case St::Waiting:
        if (immediate_) {   // CH8 is not at that level: try the other one, once
            if (++levelTries_ >= 2) {
                abortThen(After::Idle);
                emit failed(QStringLiteral("The board did not capture."));
                return;
            }
            level_ = 1 - level_;
            abortThen(After::Immediate);
        } else if (settings_.mode == LogicMode::Auto) {
            abortThen(After::Immediate);
        }
        return;
    case St::Receiving: fail(QStringLiteral("The board stopped sending (%1 of %2 samples).").arg(qMax(0, int(rx_.size()) - 4)).arg(expect_)); return;
    case St::Draining:
        rx_.clear();
        if (after_ == After::Immediate && !cancelAsked_) {
            arm(true);
        } else {
            st_ = St::Idle;
            if (after_ == After::Cancelled || cancelAsked_) emit cancelled();
        }
        return;
    default: return;
    }
}

void LogicBoard::onReadyRead() {
    if (!dev_) return;
    rx_ += dev_->readAll();
    switch (st_) {
    case St::Identifying: {
        if (idLines_ < 0) {   // draining: wait for quiet
            rx_.clear();
            timer_.start(kQuietMs);
            return;
        }
        int nl;
        while ((nl = rx_.indexOf('\n')) >= 0) {
            const QString line = QString::fromLatin1(rx_.left(nl)).trimmed();
            rx_.remove(0, nl + 1);
            if (info_.parseLine(line)) ++idLines_;
            if (line.startsWith(QLatin1String("CHANNELS:")) || idLines_ >= 5) {
                timer_.stop();
                if (!info_.complete()) {
                    st_ = St::Closed;
                    emit failed(QStringLiteral("The device on %1 is not a logic analyser.").arg(port_));
                    return;
                }
                st_ = St::Idle;
                rx_.clear();
                emit ready();
                return;
            }
        }
        return;
    }
    case St::Arming: {
        const int nl = rx_.indexOf('\n');
        if (nl < 0) return;
        const QString line = QString::fromLatin1(rx_.left(nl)).trimmed();
        rx_.remove(0, nl + 1);
        if (line != QLatin1String("CAPTURE_STARTED")) {
            fail(QStringLiteral("The board refused the capture (%1).").arg(line.left(40)));
            return;
        }
        if (cancelAsked_) {
            abortThen(After::Cancelled);
            return;
        }
        st_ = St::Waiting;
        since_.start();
        if (immediate_) {
            timer_.start(kImmediateMs + int(settings_.window * 1000));
            emit stateText(QStringLiteral("Capturing"));
        } else {
            if (settings_.mode == LogicMode::Auto) timer_.start(kAutoMs + int(settings_.window * 1000));
            else timer_.stop();
            emit stateText(QStringLiteral("Waiting for a %1").arg(logicTriggerText(settings_, names_)));
        }
        [[fallthrough]];
    }
    case St::Waiting:
        if (rx_.size() < 4) return;
        expect_ = qFromLittleEndian<quint32>(reinterpret_cast<const uchar*>(rx_.constData()));
        if (expect_ == 0 || expect_ > quint32(info_.maxSamples()) + 64) {
            fail(QStringLiteral("The board sent something unexpected."));
            return;
        }
        st_ = St::Receiving;
        timer_.start(kStallMs);
        [[fallthrough]];
    case St::Receiving:
        timer_.start(kStallMs);
        if (rx_.size() >= qint64(expect_) + 4 + 1) finishCapture();   // + the stamp-length byte
        return;
    case St::Draining:
        rx_.clear();
        timer_.start(kQuietMs);
        return;
    default:
        rx_.clear();
        return;
    }
}

void LogicBoard::finishCapture() {
    timer_.stop();
    LogicCapture c;
    c.samples = rx_.mid(4, int(expect_));
    rx_.clear();
    st_ = St::Idle;
    if (cancelAsked_) {
        emit cancelled();
        return;
    }
    c.rate = req_.frequency;
    c.trigger = immediate_ ? 10 : int(req_.pre);
    c.triggered = !immediate_;
    c.triggerText = immediate_ ? QStringLiteral("immediate") : logicTriggerText(settings_, names_);
    c.validFrom = logicValidFrom(c.samples, c.trigger);
    c.t = wallNow();
    c.board = info_.id;
    c.port = port_;
    c.simulated = sim_;
    c.names = names_;
    while (c.names.size() < kLogicChannels) c.names << QStringLiteral("CH%1").arg(c.names.size() + 1);
    c.enabled = enabled_;
    emit captured(c);
}

bool LogicBoard::waitReady(QString* error, int timeoutMs) {
    if (isReady()) return true;
    QEventLoop loop;
    QString err;
    auto c1 = connect(this, &LogicBoard::ready, &loop, &QEventLoop::quit);
    auto c2 = connect(this, &LogicBoard::failed, &loop, [&](const QString& t) {
        err = t;
        loop.quit();
    });
    QTimer::singleShot(timeoutMs, &loop, &QEventLoop::quit);
    loop.exec();
    disconnect(c1);
    disconnect(c2);
    if (isReady()) return true;
    if (error) *error = err.isEmpty() ? QStringLiteral("No logic analyser answered on %1.").arg(port_) : err;
    return false;
}

bool LogicBoard::capture(const LogicSettings& s, const QStringList& names, LogicCapture* out, QString* error, int waitMs) {
    if (!acquire(s, names)) {
        if (error) *error = QStringLiteral("the board is busy");
        return false;
    }
    QEventLoop loop;
    bool ok = false;
    QString err;
    auto c1 = connect(this, &LogicBoard::captured, &loop, [&](const LogicCapture& c) {
        *out = c;
        ok = true;
        loop.quit();
    });
    auto c2 = connect(this, &LogicBoard::failed, &loop, [&](const QString& t) {
        err = t;
        loop.quit();
    });
    auto c3 = connect(this, &LogicBoard::cancelled, &loop, &QEventLoop::quit);
    QTimer deadline;
    deadline.setSingleShot(true);
    connect(&deadline, &QTimer::timeout, this, [&] {
        err = QStringLiteral("no trigger within %1 s").arg(waitMs / 1000.0, 0, 'g', 3);
        cancel();
    });
    deadline.start(waitMs);
    loop.exec();
    disconnect(c1);
    disconnect(c2);
    disconnect(c3);
    if (!ok && error) *error = err.isEmpty() ? QStringLiteral("cancelled") : err;
    return ok;
}

// --- the simulated board ---------------------------------------------------------------------------------

SimulatedLogicDevice::SimulatedLogicDevice(QObject* parent) : QIODevice(parent) {
    clock_.start();
    open(QIODevice::ReadWrite);
}

namespace {
quint32 hash32(quint64 x) {
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdULL;
    x ^= x >> 33;
    return quint32(x);
}
}  // namespace

bool SimulatedLogicDevice::level(int ch, double t) {
    switch (ch) {
    case 0: return std::fmod(t, 1000.0) < 40.0;                      // 40 ns pulses every 1 µs
    case 1: {                                                        // a serial line: "OK\r\n" at 115200 baud every 2 ms
        static const char msg[] = "OK\r\n";
        const double bit = 1e9 / 115200, p = std::fmod(t, 2e6);
        const int byte = int(p / (10 * bit));
        if (byte >= 4) return true;
        const int pos = int((p - byte * 10 * bit) / bit);
        if (pos == 0) return false;
        if (pos == 9) return true;
        return (quint8(msg[byte]) >> (pos - 1)) & 1;
    }
    case 2: return std::fmod(t, 100000.0) < 50000.0;                 // 10 kHz square wave
    case 3: {                                                        // 8 clock pulses of 250 ns every 50 µs
        const double q = std::fmod(t, 50000.0);
        return q < 4000.0 && std::fmod(q, 500.0) < 250.0;
    }
    case 4: {                                                        // a floating input next to CH1: chatter after its edges
        const double q = std::fmod(t, 1000.0);
        const quint32 h = hash32(quint64(t / 1000.0));
        if (h % 3 == 0) return false;
        return (q >= 40.0 && q < 40.0 + 10.0 * (1 + h % 3)) || (q >= 70.0 && q < 80.0 && h % 5 == 0);
    }
    default: return false;
    }
}

qint64 SimulatedLogicDevice::readData(char* data, qint64 max) {
    const qint64 n = std::min<qint64>(max, out_.size());
    memcpy(data, out_.constData(), size_t(n));
    out_.remove(0, int(n));
    return n;
}

qint64 SimulatedLogicDevice::writeData(const char* data, qint64 len) {
    const QByteArray b(data, int(len));
    if (waiting_ && b.contains(char(0xFF))) {   // stop waiting for the trigger: no answer
        waiting_ = false;
        ++generation_;
        return len;
    }
    in_ += b;
    QByteArray body;
    while (takeLogicPacket(&in_, &body)) handle(body);
    return len;
}

void SimulatedLogicDevice::reply(const QByteArray& bytes, int delayMs) {
    const int gen = generation_;
    QTimer::singleShot(delayMs, this, [this, bytes, gen] {
        if (gen != generation_) return;
        out_ += bytes;
        emit readyRead();
    });
}

void SimulatedLogicDevice::handle(const QByteArray& body) {
    if (body.isEmpty()) return;
    if (body[0] == 0) {
        reply("LOGIC_ANALYZER_SIMULATED_V6_0\r\nFREQ:100000000\r\nBLASTFREQ:200000000\r\nBUFFER:393216\r\nCHANNELS:24\r\n", 5);
        return;
    }
    LogicRequest r;
    if (!parseLogicRequest(body, &r)) return;
    const quint32 n = r.pre + r.post;
    if (n == 0 || n > 393216 || r.frequency == 0 || r.frequency > 100000000) {
        reply("CAPTURE_ERROR\r\n", 2);
        return;
    }
    reply("CAPTURE_STARTED\r\n", 2);
    const double dt = 1e9 / r.frequency;
    const double t0 = clock_.nsecsElapsed() + 1e6;
    // where the trigger comes, in samples from t0; -1: not within 3 ms (it never comes)
    qint64 at = -1;
    if (r.type == LogicTriggerType::Complex) {
        bool match = true;
        for (int k = 0; k < r.invertedOrCount; ++k) match = match && level(r.channel + k, t0) == bool((r.value >> k) & 1);
        if (match) at = 0;
    } else {
        const bool rising = r.invertedOrCount == 0;
        bool prev = level(r.channel, t0);
        const qint64 limit = qint64(3e6 / dt);
        for (qint64 k = 1; k < limit; ++k) {
            const bool v = level(r.channel, t0 + k * dt);
            if (v != prev && v == rising) {
                at = k;
                break;
            }
            prev = v;
        }
    }
    waiting_ = true;
    if (at < 0) return;   // waits until stopped (0xFF)
    QByteArray out(4 + int(n) + 1, '\0');
    qToLittleEndian<quint32>(n, reinterpret_cast<uchar*>(out.data()));
    const double start = t0 + (at - qint64(r.pre)) * dt;
    for (quint32 i = 0; i < n; ++i) {
        quint8 v = 0;
        const double t = start + i * dt;
        for (int ch = 0; ch < 5; ++ch) v |= quint8(level(ch, t) << ch);
        out[4 + int(i)] = char(v);
    }
    const int gen = generation_;
    QTimer::singleShot(3 + int(n / 1500), this, [this, out, gen] {
        if (gen != generation_) return;
        waiting_ = false;
        out_ += out;
        emit readyRead();
    });
}

}  // namespace lt
