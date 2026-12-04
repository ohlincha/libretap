#pragma once
// The serial tap: a passive two-lead DB-9 tap on the cable between the old PC and the instrument
// (../../knowledge/lab/protocol-capture.md in the lab repo). Each lead goes to its own USB-RS232 adapter on this
// computer: line a = the lead carrying the PC's TX (DB-9 pin 3), line b = the instrument's TX (pin 2).
// The adapters only ever listen: ports are opened read-only and nothing is written or set on the modem lines.
// (The OS may raise DTR when a port opens; the tap's monitor plugs wire only RX and ground, so nothing reaches
// the link.)
#include <QFile>
#include <QStringList>
#include <QTimer>

#include <functional>
#include <memory>

#include "chunker.h"
#include "source.h"
#include "util.h"

class QSerialPort;

namespace lt {

struct LineFormat {
    int baud = 9600;
    int bits = 8;
    char parity = 'N';             // N, E, O
    int stop = 1;
    QString text() const;          // "8N1"
    static bool parse(const QString& text, LineFormat* out);   // "8N1", "7E1", …
    double byteSeconds() const;    // time of one character on the wire
};

struct TapConfig {
    QString portA, portB;          // device paths (/dev/ttyUSB0, COM3, a pseudo-terminal in tests)
    QString nameA = QStringLiteral("PC"), nameB = QStringLiteral("Instrument");
    LineFormat line;
    double gapMs = 20;             // silence that ends a chunk
};

class SerialTapSource : public Source {
    Q_OBJECT
public:
    explicit SerialTapSource(const TapConfig& c, QObject* parent = nullptr);
    ~SerialTapSource() override;
    QString id() const override { return QStringLiteral("tap"); }
    QString kind() const override { return QStringLiteral("serial-tap"); }
    QJsonObject describe() const override;
    bool start(SessionWriter* writer, QString* error) override;
    void stop() override;
    void flush() override;
    QJsonObject stats() const override;
    const TapConfig& config() const { return c_; }

protected:
    void bytesIn(int dir, const QByteArray& data);   // bytes that arrived on a line now
    virtual bool openLines(QString* error);
    virtual void closeLines();
    virtual QString label() const;
    TapConfig c_;

private:
    void write(const std::vector<Chunk>& chunks);
    Chunker chunker_;
    SessionWriter* w_ = nullptr;
    std::unique_ptr<QSerialPort> port_[2];
    QFile raw_[2];
    QTimer poll_;
    qint64 bytes_[2] = {0, 0};
    int chunks_ = 0;
    // bytes that arrive faster than the line can carry them (a driver or adapter fault: e.g. one line repeated
    // 74 000 times when a PL2303 port was reopened) are set aside in raw/impossible_<a|b>.bin, not recorded
    double lastIn_[2] = {0, 0}, budget_[2] = {0, 0};
    qint64 impossible_[2] = {0, 0};
    double impossibleSaid_[2] = {0, 0};
    QFile quarantine_[2];
    // what each line delivered so far (kept and set aside), up to 64 kB, to tell a floating input from traffic
    QByteArray seen_[2];
    bool noiseSaid_[2] = {false, false};
    void checkNoise(int dir, const QByteArray& in, double now);
};

// FTDI adapters hold received bytes up to 16 ms by default, which blurs the timing between the two lines. Returns
// a sentence with the fix when the adapter at `port` does that (Linux; empty elsewhere or when it is fine).
QString latencyHint(const QString& port);

// Finds the baud rate by listening at each common rate in turn while the link is busy and scoring how much of what
// arrives looks like text (serialtap.py guess), 8N1 or 7 data bits with parity (7O1/7E1 have the same frame length
// as 8N1, so they are told apart from the 8th bit). Noise (a floating input, pickup: 0x00/0xFF-like bytes) never
// counts as traffic. Binary protocols score low everywhere: then `sure` is false.
struct BaudGuess {
    int baud = 0;
    bool sure = false;
    bool noise = false;            // only noise arrived: wiring or pinout, not a speed problem
    QString format = QStringLiteral("8N1");
    double confidence = 0;         // 0..1: the best rate's traffic score
    QString sentence;              // plain words for the operator
    QJsonObject toJson() const;
    struct Row { int baud; qint64 bytes; double text; QByteArray sample; ByteLook look; };
    std::vector<Row> rows;
    // What each tap line saw on its own at the rate judged. Both lines are listened to together, so one dead or
    // noisy lead would otherwise hide inside the verdict: this names it (the Shimadzu 30 November case, where one
    // lead gave only 0x00 and the other only pickup, both from pins that carry no RS-232).
    struct Lead { QString port; QString name; qint64 bytes = 0; ByteLook look; };
    std::vector<Lead> leads;
    QString leadSentence;   // "" when every lead looks the same; otherwise a line per lead, for the operator
};
// What guessBaud listens through (real ports, or a simulated line in the tests): setRate configures the ports and
// clears what they hold; poll waits about 20 ms and returns what arrived on each port; now is in seconds.
struct BaudListener {
    virtual ~BaudListener() = default;
    virtual void setRate(int baud) = 0;
    virtual std::vector<QByteArray> poll() = 0;
    virtual double now() = 0;
};
// The sweep: waits for the first bytes (a line that is idle at first is not judged on its silence), then listens at
// each rate until `seconds` of traffic have passed (idle gaps do not count; at most 3 × seconds per rate).
BaudGuess guessBaudWith(BaudListener& l, const QStringList& ports, double seconds, const std::function<void(int baud)>& progress = {});
BaudGuess guessBaudCheckedWith(BaudListener& l, const QStringList& ports, double seconds, const std::function<void(int baud)>& progress = {});
// Listens on all the ports together (both tap lines). Runs an event loop; progress gets the
// rate being tried.
BaudGuess guessBaud(const QStringList& ports, double seconds, const std::function<void(int baud)>& progress = {});
// The verdict from rows already listened to (guessBaud's second half; for tests).
void judgeBaud(BaudGuess* g);
// guessBaud, and when the answer is not sure, a second sweep: a rate found both times is kept, two different rates
// give "no consistent rate" (baud 0).
BaudGuess guessBaudChecked(const QStringList& ports, double seconds, const std::function<void(int baud)>& progress = {});
const std::vector<int>& commonBauds();

}  // namespace lt
