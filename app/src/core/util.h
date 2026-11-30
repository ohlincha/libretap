#pragma once
// Small helpers shared by the library, the CLI and the GUI: the clock, byte views, names and folders.
#include <QByteArray>
#include <QJsonObject>
#include <QString>

namespace lt {

// Wall clock, seconds since 1970-01-01 UTC with microseconds: the `t` of every event (FORMAT.md).
double wallNow();

// Bytes as text with escapes, as serialtap.py shows them: printable ASCII as is, CR/LF/TAB as \r \n \t,
// a backslash doubled, everything else as \xNN.
QString textView(const QByteArray& b, int maxBytes = -1);
// "2a 49 44"
QString hexView(const QByteArray& b, int maxBytes = -1);

QString isoLocal(double t);       // 2026-11-30T10:15:00.123+01:00
QString stampName(double t);      // 20261130-101500 (local time; folder names)
QString clockText(double seconds, bool millis = true);   // 1:02:03.456 or 2:03.456

// One events.jsonl line: {"t":…,"kind":"…",<fields>}\n with t and kind first so the file reads well.
QByteArray eventLine(double t, const QString& kind, const QJsonObject& fields);

// Where recordings go: $LIBRETAP_HOME, else the GUI's choice (QSettings "workspace"), else ~/LibreTap.
QString workspaceDir();

QString recorderName();           // "LibreTap 0.1.0"

// What a stream of bytes from one serial line looks like: traffic (text, or 7-bit text with a parity bit read as
// 8N1) or noise. A floating input or electrical pickup gives runs of 0x00 and 0xFF/0xFE/…/0x80 (a spike read as a
// start bit followed by ones, or a framing error, which the serial driver delivers as 0x00); a quiet RS-232 line
// that is wired right gives nothing at all.
struct ByteLook {
    qint64 bytes = 0;
    double text = 0;               // printable, tab, CR, LF and the usual framing characters STX ETX EOT ENQ ACK NAK
    double glitch = 0;             // 0x00, 0xFF, 0xFE, 0xFC, 0xF8, 0xF0, 0xE0, 0xC0, 0x80
    int distinct = 0;
    int common = -1;               // the most common byte value
    char parity = 0;               // 'O' or 'E': 7 data bits + parity seen through 8N1 (same frame length)
    double text7 = 0;              // text score of the 7 data bits
    double edgy = 0;               // bytes that are a single run of 0s then 1s (0x00,0x80,0xC0,...,0xFF and their
                                   // mirrors): what a real line looks like when it is sampled far too fast
    bool noise() const;            // a floating input or pickup, not traffic
    // A real signal read at a rate much higher than its own: a couple of run-shaped byte values, nothing else.
    // Not a wiring fault - the lead is on a live line and the rate is wrong, which is the opposite advice.
    bool oversampled() const;
    double score() const;          // how much it looks like traffic, 0..1
    QString format() const;        // "8N1", "7O1" or "7E1"
    QString describe() const;      // "725509 bytes, all 0xFF"
};
ByteLook lookAt(const QByteArray& b);
// "line a: 725509 bytes, all 0xFF: a floating input or electrical pickup, not traffic. …"
QString noiseSentence(const QString& line, const ByteLook& l);

}  // namespace lt
