#pragma once
// Talking to the logic analyser board (logic.h) over its USB serial port, or to the simulated board (no
// hardware: pulses, a serial line, a square wave and clock bursts on CH1-CH5, the same protocol in memory).
//
// One capture at a time: acquire() arms the board and captured() brings the samples. The trigger modes:
//   Auto    an edge on the chosen channel; when none comes within 200 ms, the board is stopped and captures at
//           once, so a repeating view never freezes on a quiet line
//   Normal  waits for the edge (cancel() stops waiting)
//   Now     captures at once (a one-channel pattern on CH8 at its present level)
#include <QElapsedTimer>
#include <QIODevice>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include "logic.h"

namespace lt {

class LogicBoard : public QObject {
    Q_OBJECT
public:
    explicit LogicBoard(QObject* parent = nullptr);
    ~LogicBoard() override;

    // Opens the port (QStringLiteral("sim"): the simulated board) and asks the board who it is: ready() or
    // failed() follows. False when the port cannot be opened.
    bool open(const QString& port, QString* error);
    void openDevice(QIODevice* device, const QString& port, bool simulated);   // takes ownership (tests)
    void close();
    bool isOpen() const { return dev_ != nullptr; }
    bool isReady() const { return st_ != St::Closed && st_ != St::Identifying; }
    bool busy() const { return st_ != St::Idle; }
    bool simulated() const { return sim_; }
    QString port() const { return port_; }
    const LogicBoardInfo& info() const { return info_; }
    QString describe() const;      // "Logic analyser board on ttyACM0 (100 MHz)"

    // One capture; captured(), failed() or (after cancel()) cancelled() follows. False when busy.
    bool acquire(const LogicSettings& s, const QStringList& names = {}, quint8 enabled = 0xFF);
    void cancel();

    // Blocking helpers for the command line: wait for ready / one capture (false: error set).
    bool waitReady(QString* error, int timeoutMs = 3000);
    bool capture(const LogicSettings& s, const QStringList& names, LogicCapture* out, QString* error, int waitMs);

signals:
    void ready();
    void captured(const lt::LogicCapture& c);
    void failed(const QString& text);
    void cancelled();
    void stateText(const QString& text);   // what the board is doing, for the status line

private:
    enum class St { Closed, Identifying, Idle, Arming, Waiting, Receiving, Draining };
    enum class After { Idle, Cancelled, Immediate };
    void onReadyRead();
    void onTimer();
    void send(const QByteArray& bytes);
    void arm(bool immediate);
    void abortThen(After a);
    void fail(const QString& text);
    void finishCapture();

    QIODevice* dev_ = nullptr;
    QString port_;
    bool sim_ = false;
    St st_ = St::Closed;
    LogicBoardInfo info_;
    QByteArray rx_;
    int idLines_ = 0;
    LogicSettings settings_;
    QStringList names_;
    quint8 enabled_ = 0xFF;
    LogicRequest req_;
    bool immediate_ = false;
    int level_ = 0;                // CH8's level for the immediate capture (tried 0 first, then 1)
    int levelTries_ = 0;
    bool cancelAsked_ = false;
    After after_ = After::Idle;
    quint32 expect_ = 0;
    QTimer timer_;                 // the deadline of the present state
    QElapsedTimer since_;          // time in the present state
};

// The simulated board: answers the protocol like the real one, with made-up signals.
class SimulatedLogicDevice : public QIODevice {
    Q_OBJECT
public:
    explicit SimulatedLogicDevice(QObject* parent = nullptr);
    bool isSequential() const override { return true; }
    qint64 bytesAvailable() const override { return out_.size() + QIODevice::bytesAvailable(); }
    static bool level(int ch, double tns);   // the simulated signals: channel ch at time t (ns)

protected:
    qint64 readData(char* data, qint64 max) override;
    qint64 writeData(const char* data, qint64 len) override;

private:
    void handle(const QByteArray& body);
    void reply(const QByteArray& bytes, int delayMs);
    QByteArray in_, out_;
    bool waiting_ = false;
    int generation_ = 0;           // replies of an aborted capture are dropped
    QElapsedTimer clock_;
};

}  // namespace lt
