#pragma once
// The logic analyser: an 8-channel Raspberry Pi Pico board running the open LogicAnalyzer firmware (protocol 6,
// USB serial). It samples 8 digital inputs at up to 100 MHz into its buffer (393216 samples of 8 channels) and
// sends the buffer when the trigger comes. LibreTap shows the capture like a digital scope, summarises each
// channel in a line, and keeps captures in a recording (source kind "logic", docs/FORMAT.md) or exports them as
// CSV/VCD.
//
// This file: the capture, the protocol's packets and request, the per-channel summary, exports, storage.
// logicboard.h: talking to the board (and the simulated board).
#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <utility>
#include <vector>

namespace lt {

class SessionWriter;

constexpr int kLogicChannels = 8;

struct LogicCapture {
    QByteArray samples;            // one byte per sample, bit n = channel n (CH n+1)
    double rate = 100e6;           // samples per second
    int trigger = 0;               // sample index of the trigger (the start for an immediate capture)
    int validFrom = 0;             // samples before this were not filled by the board: no data
    bool triggered = false;        // true: the trigger edge came; false: captured at once
    QString triggerText;           // "rising edge on CH1", "immediate"
    double t = 0;                  // wall clock when the capture arrived
    QString board;                 // the board's ID line
    QString port;
    bool simulated = false;
    QStringList names;             // channel names (kLogicChannels)
    quint8 enabled = 0xFF;         // shown channels, bit n = channel n

    bool empty() const { return samples.isEmpty(); }
    int count() const { return int(samples.size()); }
    bool bit(int i, int ch) const { return (quint8(samples[i]) >> ch) & 1; }
    double seconds() const { return count() / rate; }
    double ns(int samples) const { return samples * 1e9 / rate; }
    QString name(int ch) const;
    QJsonObject meta() const;      // raw/logic_NNN.json (without the samples)
    static bool fromMeta(const QJsonObject& m, LogicCapture* out);
};

// Where the board left the start of the pre-trigger region unfilled (it reads 0 on every channel): the first
// sample with data. Leading all-zero samples before the trigger count as unfilled.
int logicValidFrom(const QByteArray& samples, int trigger);

// Per channel: steady or pulses, from the filled samples only.
struct ChannelSummary {
    bool steady = true;
    bool high = false;             // steady: the level
    int pulses = 0;                // high pulses (complete or cut by the window's ends)
    double highFraction = 0;
    double shortestHighNs = 0, shortestLowNs = 0;    // complete pulses only; 0: none
    std::vector<std::pair<double, int>> commonHigh;  // (width ns, count), commonest first, up to 4
    double periodNs = 0;           // commonest rising-to-rising time; 0: fewer than two rising edges
    QString text;                  // one line: "steady low", "250 pulses, 40 ns (×250), every 1.00 µs (1.00 MHz), 4 % high"
};
ChannelSummary summarise(const LogicCapture& c, int ch);
QString logicHeadline(const LogicCapture& c);   // "3.93 ms at 100 MHz, rising edge on CH1"
QString logicSummaryText(const LogicCapture& c);   // the headline and one line per channel
QJsonObject logicSummaryJson(const LogicCapture& c);

// Durations and rates in words: "40 ns", "8.68 µs", "1.00 MHz".
QString timeText(double seconds);
QString freqText(double hz);

// The edges of one channel: indices where the level differs from the sample before (from validFrom).
std::vector<int> logicEdges(const LogicCapture& c, int ch);

// --- the board's protocol ---------------------------------------------------------------------------------
// A packet: 55 AA, the body with AA, 55 and F0 written as F0 followed by (byte ^ F0), AA 55.
QByteArray logicPacket(const QByteArray& body);
// Takes the first complete packet out of buf (bytes before it are dropped); false while none is complete.
bool takeLogicPacket(QByteArray* buf, QByteArray* body);

enum class LogicTriggerType { Edge = 0, Complex = 1, Fast = 2, Blast = 3 };
struct LogicRequest {
    LogicTriggerType type = LogicTriggerType::Edge;
    int channel = 0;               // trigger channel (0-based); complex: the first channel of the pattern
    int invertedOrCount = 0;       // edge: 1 = falling; complex/fast: pattern length in channels
    quint16 value = 0;             // complex/fast: the pattern
    quint32 frequency = 100000000;
    quint32 pre = 0, post = 0;     // samples before and after the trigger
    int channelCount = kLogicChannels;
};
QByteArray logicRequestBody(const LogicRequest& r);       // command 1 + the 48-byte request
bool parseLogicRequest(const QByteArray& body, LogicRequest* out);

struct LogicBoardInfo {
    QString id;                    // LOGIC_ANALYZER_PICO_2_V6_0
    qint64 frequency = 100000000, blastFrequency = 0, buffer = 393216;
    int channels = 24;
    bool parseLine(const QString& line);   // true when the line was one of the five
    bool complete() const { return !id.isEmpty() && channels > 0 && buffer > 0; }
    qint64 maxSamples() const { return buffer; }   // 8-channel mode: one byte per sample
};

// What the operator asks for: the trigger and the time window.
enum class LogicMode { Auto, Normal, Now };
struct LogicSettings {
    LogicMode mode = LogicMode::Auto;
    int channel = 0;               // trigger channel, 0-based
    bool rising = true;
    double window = 100e-6;        // seconds
    double pretrigger = 0.1;       // fraction of the window before the trigger
};
// The windows offered, shortest first, and the sample rate each uses (100 MHz up to the full buffer, then less).
std::vector<double> logicWindows();
double logicRateFor(double window, const LogicBoardInfo& info);
// The request for these settings: an edge trigger, or (immediate) a one-channel pattern on CH8 at that level.
LogicRequest logicRequestFor(const LogicSettings& s, const LogicBoardInfo& info, bool immediate, int level = 0);
QString logicTriggerText(const LogicSettings& s, const QStringList& names);

// --- exports and storage ---------------------------------------------------------------------------------
QByteArray logicCsv(const LogicCapture& c);   // one row per change: time_us and the channels shown
QByteArray logicVcd(const LogicCapture& c);   // Value Change Dump (PulseView, GTKWave)

// Into a recording that is being written: raw/logic_NNN.bin + raw/logic_NNN.json and a "logic" event; adds the
// "logic" source to session.json when it is not there yet. The event written is returned.
bool writeLogicCapture(SessionWriter* w, const LogicCapture& c, QJsonObject* event, QString* error);
// A recording of its own (a project folder in the workspace, like Record makes) holding this capture.
bool saveLogicRecording(const LogicCapture& c, const QString& name, QString* projectFolder, QString* error,
                        const QString& workspace = {});
// A capture back from a session folder and its "logic" event.
bool loadLogicCapture(const QString& sessionFolder, const QJsonObject& event, LogicCapture* out, QString* error);

}  // namespace lt
