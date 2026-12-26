// LibreTapCLI: record without the window, control a running LibreTap (GUI or headless), read recordings.
// Every command takes --json for machine-readable output (one JSON object; `record --json` prints one per event).
#include <QTemporaryDir>
#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <algorithm>
#include <QPainter>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMultiMap>
#include <QTimer>
#include <QSettings>
#include <QFile>

#include <atomic>
#include <csignal>
#include <cstdio>

#include "core/tickbundle.h"
#include "core/analysis.h"
#include "core/camerasource.h"
#include "core/protocol.h"
#include "core/control.h"
#include "core/devices.h"
#include "core/logic.h"
#include "core/logicboard.h"
#include "core/ethernet.h"
#include "core/pcap.h"
#include "core/usbpcap.h"
#include "core/usbpico.h"
#include "core/match.h"
#include "core/project.h"
#include "core/recorder.h"
#include "core/serialtap.h"
#include "core/timeline.h"
#include "core/util.h"
#include "core/zipfile.h"

using namespace lt;

namespace {

const char* const kUsage = R"(LibreTapCLI — record what old vendor software says to its instrument.

Start here: `ports`, then start `record` (with --baud auto for a serial tap) BEFORE the instrument and its software
are switched on; the connect handshake happens once and is the most valuable part. Find the baud rate afterwards,
not first (`guess` listens instead of recording). Then `mark` before every change, `tail` to watch it live.

  LibreTapCLI record [--a PORT --b PORT] [--baud N|auto] [--format 8N1] [--gap MS] [--names PC,INSTR]
                     [--camera ID|auto|none] [--every S] [--demo] [--out DIR] [--name NAME] [--note TEXT]
                     [--usb-pico PORT [--usb-speed full|low]] [--ethernet IFACE|auto [--instrument-ip IP]]
                     [--seconds S] [--wait S] record until `stop`, Ctrl-C or --seconds (no window needed)
                                             (the tap is used when --a/--b are given, or when nothing else is;
                                             --baud auto keeps listening until traffic comes, or --wait S; it finds
                                             8N1, 7O1 and 7E1 and says so when only noise arrives)
  LibreTapCLI status                         the running LibreTap (window or record): recording? counts
  LibreTapCLI start                          start recording in the running window (its connections)
  LibreTapCLI mark [NOTE]                    mark this moment (what you are about to change)
  LibreTapCLI sync                           a manual clock sync (press Sync in Tick at the same moment)
  LibreTapCLI stop                           stop recording
  LibreTapCLI ports [--all]                  what is plugged in: serial adapters, cameras, in sentences
  LibreTapCLI guess PORT [PORT] [--wait S]   find the baud rate and format (8N1/7O1/7E1) while the link is busy
                                             (--wait: keep listening up to S seconds until traffic comes); tells
                                             noise from traffic: if auto locks but the bytes look like noise, run this
  LibreTapCLI tail [REC] [--since-mark N] [--all]   follow a recording as it grows: new messages as they arrive,
                                             repeats folded into a count every 10 s (--all: every message)
  LibreTapCLI relabel REC --names A,B | --swap   rename the serial tap's two sides (a, b) afterwards; bytes untouched
  LibreTapCLI sessions                       recordings in the workspace (~/LibreTap or $LIBRETAP_HOME)
  LibreTapCLI show REC [--hex] [--frames]    a recording as text (REC: folder, name, or "latest")
  LibreTapCLI match A B [--save]             clock offset and drift of session B against session A
  LibreTapCLI import REC SESSION [--offset S]   add a session folder or ZIP (e.g. from Tick) to a recording and match the
                                             clocks (refused below 60 % confidence); --offset S: session t + S =
                                             recording t, set by hand
  LibreTapCLI decode-usb DUMP [--low] [--ftdi]   decode a usb-sniffer-lite text dump (or raw/usb_stream.bin) into transfers
  LibreTapCLI pcap FILE [--ip IP]            a pcap/pcapng file as conversations and packet summaries
  LibreTapCLI import-usbpcap FILE [--device VID:PID|ADDRESS]… [--hubs] [--all] [--name NAME]
                                             a Windows USBPcap capture as a new recording, chosen devices only
                                             (without --device: lists the devices; keyboards may hold passwords)
  LibreTapCLI camera [--id ID]               the camera's picture: readability of the screen's text, screen region,
                                             settings (the running LibreTap's camera, else opens ID or the first)
  LibreTapCLI camera set NAME=VALUE…         change settings (exposure_auto, exposure, gain, brightness, contrast,
                                             sharpness, focus_auto, focus, …; Linux cameras); saved for this camera
  LibreTapCLI camera reset | optimise        camera defaults | set exposure and focus for the screen
  LibreTapCLI camera region auto|whole|X,Y,W,H   where the screen is (fractions of the picture)
  LibreTapCLI camera still FILE.jpg          save the current full-resolution picture
  LibreTapCLI logic [--now | --trigger CH [--falling]] [--window US] [--wait S] [--names A,B,…] [--name N]
                     [--csv FILE] [--vcd FILE] [--port P|sim]
                                             one capture with the logic analyser board (8 channels, up to 100 MHz)
                                             and a line per channel: steady, or pulses, shortest and commonest
                                             widths, period. Default: an edge on CH1, else at once after 2.5 s;
                                             --trigger waits for the edge up to --wait S (10). --name saves it as a
                                             recording; --port sim: the simulated board. When the window's logic
                                             view is open, its board takes the capture (and --name adds it to the
                                             window's recording while it records)
  LibreTapCLI tick [copy FOLDER]             the Tick that came with LibreTap; `copy` puts it in FOLDER/Tick
                                             (e.g. a USB stick) to run on the old PC without installing

Analysis (REC: folder, name or "latest"; a moment is --mark N or --at SECONDS from the start):
  LibreTapCLI exchanges REC                  questions and answers per link, repeats folded, with counts and timing
  LibreTapCLI diff REC --mark A --mark B     what differs between two moments, per kind of message, byte by byte
  LibreTapCLI hints REC [--family TEXT]      per kind of message: text/binary, line end, header, length field,
                                             checksum candidates, what varies (and how it follows the marks)
  LibreTapCLI grep REC TEXT | hex:AA BB      messages containing it
  LibreTapCLI stats REC                      links, messages, bytes, kinds of message, marks, pictures
  LibreTapCLI screen REC --at T|--mark N --out FILE.png   the screen (camera or Tick) at that moment
               [--after FILE.png]            also the first changed picture after it, changes outlined (cause and
                                             effect around a message: --at its time from `show`)
  LibreTapCLI keyframes REC [--out DIR]      moments where the screen changed near a mark or a changed command
  LibreTapCLI export REC --ai DIR            index.md + traffic, exchanges, hints, diffs between marks, key frames
  LibreTapCLI decode REC --protocol FILE [--unexplained]  each message in a sentence, and how much is explained

Add --json to any command for JSON output. The window and `record` listen on a local socket (libretap-<user>,
or $LIBRETAP_CONTROL), so status/start/mark/sync/stop reach whichever is running.
)";

bool gJson = false;

void out(const QString& s) {
    std::fputs(s.toUtf8().constData(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

void err_(const QString& s) {
    std::fputs(s.toUtf8().constData(), stderr);
    std::fputc('\n', stderr);
}

void outJson(const QJsonObject& o) { out(QString::fromUtf8(QJsonDocument(o).toJson(gJson ? QJsonDocument::Compact : QJsonDocument::Indented))); }

int fail(const QString& text, int code = 1) {
    if (gJson) outJson({{QStringLiteral("ok"), false}, {QStringLiteral("error"), text}});
    else std::fprintf(stderr, "%s\n", text.toUtf8().constData());
    return code;
}

std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }

QString newestProject(const QString& ws) {
    QDir d(ws);
    QStringList names = d.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (int i = names.size() - 1; i >= 0; --i)
        if (QFileInfo::exists(d.filePath(names[i] + QStringLiteral("/project.json")))) return d.filePath(names[i]);
    return {};
}

QString gZipError;   // why the ZIP given as a recording could not be opened

// A folder, a ZIP holding one, a name in the workspace (project or session inside one), or "latest".
QString resolve(const QString& x) {
    if (QFileInfo(x).isDir()) return QFileInfo(x).absoluteFilePath();
    if (x.endsWith(QLatin1String(".zip"), Qt::CaseInsensitive) && QFileInfo(x).isFile()) return openZip(x, workspaceDir(), &gZipError);
    const QString ws = workspaceDir();
    if (x == QLatin1String("latest")) return newestProject(ws);
    if (QFileInfo(QDir(ws).filePath(x)).isDir()) return QDir(ws).filePath(x);
    for (const QString& p : QDir(ws).entryList(QDir::Dirs | QDir::NoDotAndDotDot))
        if (QFileInfo(QDir(ws).filePath(p + QLatin1Char('/') + x)).isDir()) return QDir(ws).filePath(p + QLatin1Char('/') + x);
    return {};
}

QString noRecording(const QString& target) {
    return gZipError.isEmpty() ? QStringLiteral("no recording %1 (try LibreTapCLI sessions)").arg(target) : gZipError;
}

QString describeEventLine(const QJsonObject& e, double t0, bool pcB) {
    const QString kind = e.value(QStringLiteral("kind")).toString();
    const double rel = e.value(QStringLiteral("t")).toDouble() - t0;
    if (kind == QLatin1String("data")) {
        const QByteArray b = QByteArray::fromHex(e.value(QStringLiteral("hex")).toString().toLatin1());
        const QString dir = e.value(QStringLiteral("dir")).toString();
        return QStringLiteral("%1  %2  %3").arg(rel, 9, 'f', 3).arg((dir == QLatin1String("a") || dir == QLatin1String("out")) != pcB ? QStringLiteral("PC>INSTR") : QStringLiteral("INSTR>PC"), textView(b));
    }
    if (kind == QLatin1String("mark"))
        return QStringLiteral("--- mark %1 at %2 s  %3").arg(e.value(QStringLiteral("n")).toInt()).arg(rel, 0, 'f', 3).arg(e.value(QStringLiteral("note")).toString());
    if (kind == QLatin1String("sync")) return QStringLiteral("--- sync %1 at %2 s").arg(e.value(QStringLiteral("n")).toInt()).arg(rel, 0, 'f', 3);
    if (kind == QLatin1String("frame")) return {};
    return QStringLiteral("    (%1) %2").arg(kind, e.value(QStringLiteral("text")).toString());
}

int cmdRecord(const QStringList& args) {
    QCommandLineParser p;
    p.addOptions({{QStringLiteral("a"), QStringLiteral("PC side port"), QStringLiteral("port")},
                  {QStringLiteral("b"), QStringLiteral("instrument side port"), QStringLiteral("port")},
                  {QStringLiteral("baud"), QStringLiteral("baud rate or auto"), QStringLiteral("n"), QStringLiteral("9600")},
                  {QStringLiteral("format"), QStringLiteral("frame format"), QStringLiteral("f"), QStringLiteral("8N1")},
                  {QStringLiteral("gap"), QStringLiteral("ms of silence that ends a chunk"), QStringLiteral("ms"), QStringLiteral("20")},
                  {QStringLiteral("names"), QStringLiteral("names of the two sides"), QStringLiteral("a,b")},
                  {QStringLiteral("camera"), QStringLiteral("camera id, auto or none"), QStringLiteral("id"), QStringLiteral("none")},
                  {QStringLiteral("every"), QStringLiteral("seconds between stills"), QStringLiteral("s"), QStringLiteral("0.5")},
                  {QStringLiteral("demo"), QStringLiteral("a simulated instrument")},
                  {QStringLiteral("no-tap"), QStringLiteral("camera only")},
                  {QStringLiteral("out"), QStringLiteral("workspace"), QStringLiteral("dir")},
                  {QStringLiteral("name"), QStringLiteral("added to the folder name"), QStringLiteral("name")},
                  {QStringLiteral("note"), QStringLiteral("session note"), QStringLiteral("text")},
                  {QStringLiteral("seconds"), QStringLiteral("stop after"), QStringLiteral("s")},
                  {QStringLiteral("wait"), QStringLiteral("with --baud auto: give up after S seconds without traffic"), QStringLiteral("s")},
                  {QStringLiteral("hex"), QStringLiteral("hex under each chunk")},
                  {QStringLiteral("usb-pico"), QStringLiteral("the Pico USB sniffer's port"), QStringLiteral("port")},
                  {QStringLiteral("usb-speed"), QStringLiteral("full or low"), QStringLiteral("speed"), QStringLiteral("full")},
                  {QStringLiteral("ethernet"), QStringLiteral("network interface or auto"), QStringLiteral("iface")},
                  {QStringLiteral("instrument-ip"), QStringLiteral("only traffic to/from this address"), QStringLiteral("ip")},
                  {QStringLiteral("json"), QStringLiteral("JSON")}});
    if (!p.parse(QStringList{QStringLiteral("record")} + args)) return fail(p.errorText(), 2);
    RecordOptions o;
    o.demo = p.isSet(QStringLiteral("demo"));
    o.usb = p.isSet(QStringLiteral("usb-pico"));
    o.pico.port = p.value(QStringLiteral("usb-pico"));
    o.pico.lowSpeed = p.value(QStringLiteral("usb-speed")) == QLatin1String("low");
    o.ethernet = p.isSet(QStringLiteral("ethernet"));
    o.eth.iface = p.value(QStringLiteral("ethernet")) == QLatin1String("auto") ? QString() : p.value(QStringLiteral("ethernet"));
    o.eth.instrumentIp = p.value(QStringLiteral("instrument-ip"));
    // the serial tap: when its ports are given, or when nothing else is asked for
    o.tap = !p.isSet(QStringLiteral("no-tap")) && (p.isSet(QStringLiteral("a")) || (!o.usb && !o.ethernet));
    o.workspace = p.value(QStringLiteral("out"));
    o.name = p.value(QStringLiteral("name"));
    o.note = p.value(QStringLiteral("note"));
    o.stillEvery = p.value(QStringLiteral("every")).toDouble();
    TapConfig& tc = o.tapConfig;
    tc.gapMs = p.value(QStringLiteral("gap")).toDouble();
    if (!LineFormat::parse(p.value(QStringLiteral("format")), &tc.line)) return fail(QStringLiteral("frame format like 8N1 or 7E1 expected"), 2);
    if (p.isSet(QStringLiteral("names"))) {
        const QStringList n = p.value(QStringLiteral("names")).split(QLatin1Char(','));
        if (n.size() != 2 || n[0].trimmed().isEmpty() || n[1].trimmed().isEmpty())
            return fail(QStringLiteral("--names takes the two sides' names separated by a comma, no space: --names PC,Instrument "
                                       "(line a first). Got \"%1\".").arg(p.value(QStringLiteral("names"))), 2);
        tc.nameA = n[0], tc.nameB = n[1];
    }
    if (o.usb && o.pico.port == QLatin1String("auto")) {
        const auto picos = listPicos();
        if (picos.empty()) return fail(QStringLiteral("no USB sniffer (Pico) found"));
        o.pico.port = picos.front().path;
    }
    if (o.tap && !o.demo) {
        const TapGuess g = guessTap(listAdapters());
        tc.portA = p.isSet(QStringLiteral("a")) ? p.value(QStringLiteral("a")) : g.a;
        tc.portB = p.isSet(QStringLiteral("b")) ? p.value(QStringLiteral("b")) : g.b;
        if (tc.portA.isEmpty() || tc.portB.isEmpty()) return fail(g.sentence + QStringLiteral(" (or give --a and --b, or --demo)"));
        if (p.value(QStringLiteral("baud")) == QLatin1String("auto")) {
            // started before the instrument and its software, as it should be: keep listening until traffic comes
            // (--wait S to give up after S seconds; Ctrl-C stops)
            const double wait = p.isSet(QStringLiteral("wait")) ? p.value(QStringLiteral("wait")).toDouble() : -1;
            std::signal(SIGINT, onSignal);
            std::signal(SIGTERM, onSignal);
            QElapsedTimer waited;
            waited.start();
            if (!gJson) out(QStringLiteral("finding the baud rate: start the instrument and its software now; listening until "
                                           "traffic comes%1 (Ctrl-C stops)…")
                                .arg(wait >= 0 ? QStringLiteral(" or %1 s have passed").arg(wait) : QString()));
            BaudGuess bg;
            QString lastSaid;
            for (;;) {
                bg = guessBaudChecked({tc.portA, tc.portB}, 2.0);
                if (bg.baud || gStop || (wait >= 0 && waited.elapsed() / 1000.0 >= wait)) break;
                if (!gJson && bg.sentence != lastSaid) out(bg.sentence + QStringLiteral(" Still listening…"));
                lastSaid = bg.sentence;
            }
            if (!gJson) out(bg.sentence);
            if (!bg.baud) return fail(bg.sentence);
            tc.line.baud = bg.baud;
            LineFormat::parse(bg.format, &tc.line);
        } else {
            tc.line.baud = p.value(QStringLiteral("baud")).toInt();
        }
    }
    // the camera: wait until it delivers (or fails) before the session starts
    CameraFeed feed;
    QString cam = p.value(QStringLiteral("camera"));
    if (cam == QLatin1String("auto")) {
        const auto list = Camera::list(o.demo);
        cam = list.empty() ? QString() : list.front().id;
    }
    if (!cam.isEmpty() && cam != QLatin1String("none")) {
        QEventLoop loop;
        QString camErr;
        bool opened = false;   // set and quit in one slot: as two, the loop could end before the second one ran
        QObject::connect(&feed, &CameraFeed::opened, &loop, [&] { opened = true, loop.quit(); });
        QObject::connect(&feed, &CameraFeed::failed, &loop, [&](const QString& e) { camErr = e, loop.quit(); });
        QTimer::singleShot(60000, &loop, &QEventLoop::quit);
        feed.open(cam);
        loop.exec();
        if (!camErr.isEmpty()) return fail(QStringLiteral("camera: ") + camErr);
        if (!opened) return fail(QStringLiteral("camera: %1 sent no picture within 60 s").arg(cam));
    }
    Recorder rec;
    rec.setCamera(&feed);
    rec.cameraHandler = [&](const QJsonObject& r) { return cameraCommand(&feed, r); };
    ControlServer server([&](const QJsonObject& r) { return rec.handleCommand(r); });
    QString err;
    if (!server.listen(&err)) return fail(err);
    double t0 = 0;
    const bool pcB = pcByNames(tc.nameA, tc.nameB) == 1;
    const bool hex = p.isSet(QStringLiteral("hex"));
    bool headerDone = false;
    std::vector<QJsonObject> early;   // events written while starting: printed after the "started" line
    std::function<void(const QJsonObject&)> print = [&](const QJsonObject& e) {
        if (!headerDone) {
            early.push_back(e);
            return;
        }
        if (gJson) {
            out(QString::fromUtf8(QJsonDocument(e).toJson(QJsonDocument::Compact)));
            return;
        }
        const QString line = describeEventLine(e, t0, pcB && e.value(QStringLiteral("src")).toString() == QLatin1String("tap"));
        if (!line.isEmpty()) out(line);
        if (hex && e.value(QStringLiteral("kind")).toString() == QLatin1String("data"))
            out(QStringLiteral("            ") + hexView(QByteArray::fromHex(e.value(QStringLiteral("hex")).toString().toLatin1())));
    };
    QObject::connect(&rec, &Recorder::recorded, [&](const QJsonObject& e) { print(e); });
    QObject::connect(&rec, &Recorder::problem, [&](const QString& t) { std::fprintf(stderr, "problem: %s\n", t.toUtf8().constData()); });
    t0 = wallNow();
    if (!rec.start(o, &err)) return fail(err);
    const QJsonObject st = rec.status();
    if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("started"), true}, {QStringLiteral("project"), rec.projectFolder()},
                        {QStringLiteral("session"), rec.sessionFolder()}, {QStringLiteral("control"), controlName()}});
    else
        out(QStringLiteral("recording into %1\n%2\nmark: LibreTapCLI mark \"note\"   sync: LibreTapCLI sync   stop: LibreTapCLI stop (or Ctrl-C)")
                .arg(rec.projectFolder(),
                     o.demo ? QStringLiteral("demo instrument")
                            : QStringList{o.tap ? QStringLiteral("serial tap: PC side %1, instrument side %2, %3 baud %4").arg(tc.portA, tc.portB).arg(tc.line.baud).arg(tc.line.text()) : QString(),
                                          o.usb ? QStringLiteral("USB sniffer on %1 (usb-sniffer-lite: one capture, do one action, then stop; USB Sniffer Stream: continuous)").arg(o.pico.port) : QString(),
                                          o.ethernet ? QStringLiteral("network on %1").arg(o.eth.iface.isEmpty() ? QStringLiteral("(auto)") : o.eth.iface) : QString()}
                                  .filter(QRegularExpression(QStringLiteral("."))).join(QStringLiteral("; "))));
    headerDone = true;
    for (const QJsonObject& e : early) print(e);
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    QEventLoop loop;
    QObject::connect(&rec, &Recorder::stopped, &loop, &QEventLoop::quit);
    QTimer watch;
    QObject::connect(&watch, &QTimer::timeout, [&] {
        if (gStop) rec.stop();
    });
    watch.start(100);
    if (p.isSet(QStringLiteral("seconds"))) QTimer::singleShot(int(p.value(QStringLiteral("seconds")).toDouble() * 1000), &rec, &Recorder::stop);
    loop.exec();
    // let the control client that asked us to stop read its answer
    QEventLoop drain;
    QTimer::singleShot(200, &drain, &QEventLoop::quit);
    drain.exec();
    feed.close();
    const QJsonObject done = rec.status();
    if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("stopped"), true}, {QStringLiteral("project"), rec.projectFolder()},
                        {QStringLiteral("session"), rec.sessionFolder()}, {QStringLiteral("stats"), done.value(QStringLiteral("stats"))}});
    else {
        const QJsonObject s = done.value(QStringLiteral("stats")).toObject();
        out(QStringLiteral("stopped: %1 bytes from %2 (a), %3 from %4 (b), %5 marks, %6 stills; saved in %7")
                .arg(s.value(QStringLiteral("bytes_a")).toInt()).arg(tc.nameA)
                .arg(s.value(QStringLiteral("bytes_b")).toInt()).arg(tc.nameB)
                .arg(s.value(QStringLiteral("marks")).toInt()).arg(s.value(QStringLiteral("stills")).toInt()).arg(rec.projectFolder()));
        // do the names fit the traffic?  (which side asks, from the timing)
        Project pr;
        QString perr;
        if (Project::load(rec.projectFolder(), &pr, &perr)) {
            Timeline ptl;
            ptl.build(pr);
            QStringList notes;
            messages(pr, ptl, &notes);
            for (const QString& n : notes) out(QStringLiteral("note: %1").arg(n));
        }
    }
    return 0;
}

int cmdDecodeUsb(const QStringList& args) {
    QString path;
    bool low = false, ftdi = false;
    for (const QString& a : args) {
        if (a == QLatin1String("--low")) low = true;
        else if (a == QLatin1String("--ftdi")) ftdi = true;
        else path = a;
    }
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) return fail(QStringLiteral("cannot read %1").arg(path), 2);
    const QByteArray bytes = f.readAll();
    const QString text = QString::fromLatin1(bytes);
    UsbDecoder d(low || text.contains(QLatin1String("Capture speed       : Low")), ftdi);
    if (bytes.startsWith(char(0xA5))) d.feedStream(bytes);   // USB Sniffer Stream's raw/usb_stream.bin
    else d.feed(text);
    if (gJson) {
        QJsonArray evs;
        for (const UsbEvent& e : d.events) {
            QJsonObject o{{QStringLiteral("t_ms"), e.tMs}, {QStringLiteral("what"), e.what}};
            if (e.addr >= 0) o.insert(QStringLiteral("addr"), e.addr);
            if (e.ep >= 0) o.insert(QStringLiteral("ep"), e.ep);
            if (!e.dir.isEmpty()) o.insert(QStringLiteral("dir"), e.dir);
            if (!e.data.isEmpty()) o.insert(QStringLiteral("hex"), QString::fromLatin1(e.data.toHex()));
            evs.append(o);
        }
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("events"), evs}, {QStringLiteral("summary"), QJsonArray::fromStringList(d.summary())}});
        return 0;
    }
    for (const UsbEvent& e : d.events) {
        QString s = QStringLiteral("%1 ms  dev %2 ep%3 %4  %5").arg(e.tMs, 11, 'f', 3).arg(e.addr >= 0 ? QString::number(e.addr) : QStringLiteral("-"), -3)
                        .arg(e.ep >= 0 ? QString::number(e.ep) : QStringLiteral("-"), -2).arg(e.dir, -3).arg(e.what);
        if (!e.data.isEmpty() && !e.control) s += QStringLiteral("  ") + textView(e.data);
        out(s);
        if (!e.data.isEmpty() && e.control) out(QStringLiteral("%1%2").arg(QString(17, QLatin1Char(' ')), hexView(e.data)));
    }
    for (const QString& l : d.summary()) out(l);
    return 0;
}

int cmdPcap(const QStringList& args) {
    QString path, ip;
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == QLatin1String("--ip") && i + 1 < args.size()) ip = args[++i];
        else path = args[i];
    }
    std::vector<Packet> packets;
    QString err;
    if (!PcapReader::readFile(path, &packets, &err)) return fail(err, 2);
    NetFlows f(ip);
    for (const Packet& p : packets) f.add(p);
    f.flush();
    const auto evs = f.take();
    const double t0 = packets.empty() ? 0 : packets.front().t;
    if (gJson) {
        QJsonArray arr;
        for (const auto& e : evs) {
            QJsonObject o = e.fields;
            o.insert(QStringLiteral("t"), e.t);
            o.insert(QStringLiteral("kind"), e.kind);
            arr.append(o);
        }
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("events"), arr}, {QStringLiteral("stats"), f.stats()}});
        return 0;
    }
    for (const auto& e : evs) {
        if (e.kind == QLatin1String("data"))
            out(QStringLiteral("%1  %2  %3  %4").arg(clockText(e.t - t0), 11).arg(e.fields.value(QStringLiteral("dir")).toString() == QLatin1String("a") ? QStringLiteral("PC>INSTR") : QStringLiteral("INSTR>PC"))
                    .arg(e.fields.value(QStringLiteral("proto")).toString().toUpper(), textView(QByteArray::fromHex(e.fields.value(QStringLiteral("hex")).toString().toLatin1()))));
        else
            out(QStringLiteral("%1  %2").arg(clockText(e.t - t0), 11).arg(e.fields.value(QStringLiteral("text")).toString()));
    }
    out(QString::fromUtf8(QJsonDocument(f.stats()).toJson(QJsonDocument::Compact)));
    return 0;
}

int cmdImportUsbPcap(const QStringList& args) {
    QString file, name;
    UsbPcapFilter f;
    for (int i = 0; i < args.size(); ++i) {
        const QString& a = args[i];
        if (a == QLatin1String("--device") && i + 1 < args.size()) {
            const QString v = args[++i];
            bool num = false;
            const int addr = v.toInt(&num);
            if (num) f.addresses.insert(addr);
            else f.ids << v.toLower();
        } else if (a == QLatin1String("--hubs")) f.hubs = true;
        else if (a == QLatin1String("--all")) f.all = true;
        else if (a == QLatin1String("--name") && i + 1 < args.size()) name = args[++i];
        else file = a;
    }
    QString err;
    UsbPcapResult scan;
    if (!scanUsbPcap(file, &scan, &err)) return fail(err, 2);
    auto listDevices = [&](const UsbPcapResult& r) {
        QJsonArray arr;
        for (const UsbPcapDevice& d : r.devices) arr.append(d.toJson());
        return arr;
    };
    if (f.ids.isEmpty() && f.addresses.empty() && !f.all && !f.hubs) {
        if (gJson) {
            outJson({{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("choose devices with --device")}, {QStringLiteral("devices"), listDevices(scan)}});
        } else {
            out(QStringLiteral("devices in %1 (choose with --device VID:PID or ADDRESS; keyboards and USB sticks may hold private data):").arg(file));
            for (const UsbPcapDevice& d : scan.devices)
                out(QStringLiteral("  address %1  %2  %3, %4 transfers, %5 bytes").arg(d.addr, 3).arg(d.id.isEmpty() ? QStringLiteral("?        ") : d.id, d.kind).arg(d.transfers).arg(d.bytes));
        }
        return 2;
    }
    QString base = stampName(scan.t0) + QStringLiteral("-usbpcap") + (name.isEmpty() ? QString() : QLatin1Char('-') + name);
    const QString folder = QDir(workspaceDir()).filePath(base);
    Project p;
    if (!Project::create(folder, &p, &err)) return fail(err);
    SessionWriter w;
    const QString sessionFolder = QDir(folder).filePath(base);
    if (!w.create(sessionFolder, {{QStringLiteral("recorder"), recorderName() + QStringLiteral(" (USBPcap import)")},
                                  {QStringLiteral("started"), isoLocal(scan.t0)}, {QStringLiteral("t_started"), scan.t0},
                                  {QStringLiteral("imported_from"), QFileInfo(file).fileName()},
                                  {QStringLiteral("host"), QString()}, {QStringLiteral("os"), QStringLiteral("Windows (USBPcap)")}}, &err))
        return fail(err);
    UsbPcapResult r;
    if (!importUsbPcap(file, &w, f, &r, &err)) return fail(err);
    QJsonArray kept;
    for (const UsbPcapDevice& d : r.devices)
        if (d.kept) kept.append(d.toJson());
    w.setSources({QJsonObject{{QStringLiteral("id"), QStringLiteral("usb")}, {QStringLiteral("kind"), QStringLiteral("usbpcap")},
                              {QStringLiteral("label"), QStringLiteral("USBPcap: %1").arg(QFileInfo(file).fileName())},
                              {QStringLiteral("devices"), kept}, {QStringLiteral("dropped_transfers"), r.dropped}}});
    w.finish();
    p.addSession(sessionFolder, &err);
    p.save(&err);
    if (gJson) {
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("project"), folder}, {QStringLiteral("written"), r.written},
                 {QStringLiteral("dropped"), r.dropped}, {QStringLiteral("devices"), listDevices(r)}});
    } else {
        out(QStringLiteral("imported %1 transfers into %2; %3 transfers of other devices left out").arg(r.written).arg(folder).arg(r.dropped));
        for (const UsbPcapDevice& d : r.devices)
            out(QStringLiteral("  %1 address %2  %3  %4").arg(d.kept ? QStringLiteral("kept   ") : QStringLiteral("dropped")).arg(d.addr, 3).arg(d.id.isEmpty() ? QStringLiteral("?") : d.id, d.kind));
    }
    return 0;
}

struct Rec {
    Project p;
    Timeline tl;
    std::vector<Msg> msgs;
    QStringList sideNotes;
};

bool openRec(const QString& target, Rec* r, QString* err) {
    const QString path = resolve(target.isEmpty() ? QStringLiteral("latest") : target);
    if (path.isEmpty()) {
        *err = noRecording(target);
        return false;
    }
    if (!Project::load(path, &r->p, err)) return false;
    r->tl.build(r->p);
    r->msgs = messages(r->p, r->tl, &r->sideNotes);
    if (!gJson)
        for (const QString& n : r->sideNotes) err_(QStringLiteral("note: %1").arg(n));
    if (!gJson)
        for (const ProjectSession& s : r->p.sessions)
            for (const QString& n : s.session.notes) err_(QStringLiteral("note: %1").arg(n));
    return true;
}

// positional arguments and --key value options
struct Args {
    QStringList pos;
    QMultiMap<QString, QString> opt;
    QStringList flags;
    Args(const QStringList& a, const QStringList& valued) {
        for (int i = 0; i < a.size(); ++i) {
            if (a[i].startsWith(QLatin1String("--"))) {
                const QString k = a[i].mid(2);
                if (valued.contains(k) && i + 1 < a.size()) opt.insert(k, a[++i]);
                else flags << k;
            } else {
                pos << a[i];
            }
        }
    }
    QStringList all(const QString& k) const {
        QStringList v = opt.values(k);
        std::reverse(v.begin(), v.end());
        return v;
    }
};

int cmdExchanges(const QStringList& a) {
    Args args(a, {});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    const auto ex = exchanges(r.msgs);
    if (gJson) {
        QJsonArray arr;
        for (const auto& g : ex) arr.append(g.toJson());
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("exchanges"), arr}});
        return 0;
    }
    for (const auto& g : ex) out(QStringLiteral("%1  %2").arg(clockText(g.first - r.tl.start), 11).arg(g.sentence()));
    return 0;
}

int cmdDiff(const QStringList& a) {
    Args args(a, {QStringLiteral("mark"), QStringLiteral("at")});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    QStringList specs;
    QList<bool> isMark;
    for (int i = 0; i < a.size(); ++i)
        if ((a[i] == QLatin1String("--mark") || a[i] == QLatin1String("--at")) && i + 1 < a.size()) specs << a[i + 1], isMark << (a[i] == QLatin1String("--mark"));
    if (specs.size() != 2) return fail(QStringLiteral("diff needs two moments: --mark A --mark B, or --at T1 --at T2"), 2);
    double f[2], t[2];
    QString label[2];
    for (int k = 0; k < 2; ++k)
        if (!resolveMoment(r.tl, r.p, specs[k], isMark[k], &f[k], &t[k], &label[k], &err)) return fail(err, 2);
    const auto rows = diffMoments(r.msgs, f[0], t[0], f[1], t[1]);
    if (gJson) {
        QJsonArray arr;
        for (const auto& d : rows) arr.append(d.toJson());
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("a"), label[0]}, {QStringLiteral("b"), label[1]}, {QStringLiteral("rows"), arr}});
        return 0;
    }
    out(QStringLiteral("A = %1, B = %2 (the last message of each kind; changed bytes marked ^)").arg(label[0], label[1]));
    for (const auto& d : rows) {
        if (d.status == QLatin1String("same") && !args.flags.contains(QStringLiteral("all"))) continue;
        out(QStringLiteral("%1  [%2]").arg(d.family, d.status));
        auto show = [&](const char* tag, const Msg* m) {
            if (!m) return;
            out(QStringLiteral("  %1  %2").arg(QLatin1String(tag), m->text));
            QString hx = hexView(m->bytes, 64), carets;
            for (int i = 0; i < std::min<int>(int(m->bytes.size()), 64); ++i)
                carets += std::find(d.changed.begin(), d.changed.end(), i) != d.changed.end() ? QStringLiteral("^^ ") : QStringLiteral("   ");
            out(QStringLiteral("     %1").arg(hx));
            if (d.status == QLatin1String("changed")) out(QStringLiteral("     %1").arg(carets.trimmed().isEmpty() ? QString() : carets));
        };
        show("A", d.a);
        show("B", d.b);
    }
    const int same = int(std::count_if(rows.begin(), rows.end(), [](const DiffRow& d) { return d.status == QLatin1String("same"); }));
    if (same) out(QStringLiteral("(%1 kinds of message are the same; --all shows them)").arg(same));
    return 0;
}

int cmdHints(const QStringList& a) {
    Args args(a, {QStringLiteral("family")});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    const QString only = args.opt.value(QStringLiteral("family"));
    QJsonArray arr;
    for (const auto& h : hints(r.msgs, r.tl)) {
        if (!only.isEmpty() && !h.family.contains(only, Qt::CaseInsensitive)) continue;
        if (gJson) arr.append(h.toJson());
        else out(h.lines().join(QLatin1Char('\n')));
    }
    if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("families"), arr}});
    return 0;
}

int cmdGrep(const QStringList& a) {
    Args args(a, {});
    if (args.pos.size() < 2) return fail(QStringLiteral("grep REC TEXT (or hex:AA BB)"), 2);
    Rec r;
    QString err;
    if (!openRec(args.pos[0], &r, &err)) return fail(err);
    const QString pat = args.pos.mid(1).join(QLatin1Char(' '));
    const bool hex = pat.startsWith(QLatin1String("hex:"));
    const QByteArray needle = hex ? QByteArray::fromHex(pat.mid(4).toLatin1()) : pat.toLatin1();
    QJsonArray arr;
    for (const Msg& m : r.msgs) {
        const bool hit = m.bytes.contains(needle) || (!hex && m.text.contains(pat, Qt::CaseInsensitive));
        if (!hit) continue;
        if (gJson) arr.append(QJsonObject{{QStringLiteral("t"), m.t}, {QStringLiteral("rel"), m.t - r.tl.start}, {QStringLiteral("link"), m.link},
                                          {QStringLiteral("to_instrument"), m.role == 0}, {QStringLiteral("text"), m.text}, {QStringLiteral("hex"), QString::fromLatin1(m.bytes.toHex())}});
        else out(QStringLiteral("%1  %2 %3  %4").arg(clockText(m.t - r.tl.start), 11).arg(m.link, m.role ? QStringLiteral("←") : QStringLiteral("→"), m.text));
    }
    if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("matches"), arr}});
    return 0;
}

int cmdStats(const QStringList& a) {
    Args args(a, {});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    QJsonObject s = stats(r.p, r.tl, r.msgs);
    if (gJson) {
        s.insert(QStringLiteral("ok"), true);
        outJson(s);
        return 0;
    }
    out(QStringLiteral("%1: %2, %3 messages of %4 kinds, %5 marks, %6 syncs").arg(r.p.name, clockText(s.value(QStringLiteral("seconds")).toDouble(), false))
            .arg(s.value(QStringLiteral("messages")).toInt()).arg(s.value(QStringLiteral("families")).toInt())
            .arg(s.value(QStringLiteral("marks")).toInt()).arg(s.value(QStringLiteral("syncs")).toInt()));
    for (const QJsonValue& v : s.value(QStringLiteral("links")).toArray()) {
        const QJsonObject l = v.toObject();
        out(QStringLiteral("  %1: %2 messages (%3 bytes) to the instrument, %4 (%5 bytes) back").arg(l.value(QStringLiteral("link")).toString())
                .arg(l.value(QStringLiteral("messages_to_instrument")).toInt()).arg(l.value(QStringLiteral("bytes_to_instrument")).toInt())
                .arg(l.value(QStringLiteral("messages_from_instrument")).toInt()).arg(l.value(QStringLiteral("bytes_from_instrument")).toInt()));
    }
    for (const QJsonValue& v : s.value(QStringLiteral("pictures")).toArray())
        out(QStringLiteral("  pictures: %1, %2").arg(v.toObject().value(QStringLiteral("label")).toString()).arg(v.toObject().value(QStringLiteral("count")).toInt()));
    return 0;
}

int cmdScreen(const QStringList& a) {
    Args args(a, {QStringLiteral("at"), QStringLiteral("mark"), QStringLiteral("out"), QStringLiteral("picture"), QStringLiteral("after")});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    double t;
    if (args.opt.contains(QStringLiteral("mark"))) {
        double f, to;
        QString label;
        if (!resolveMoment(r.tl, r.p, args.opt.value(QStringLiteral("mark")), true, &f, &to, &label, &err)) return fail(err, 2);
        t = f + 0.5;   // just after the mark: what the operator was looking at
    } else {
        t = r.tl.start + args.opt.value(QStringLiteral("at"), QStringLiteral("0")).toDouble();
    }
    const QString file = args.opt.value(QStringLiteral("out"), QStringLiteral("screen.png"));
    double ft = 0;
    const QImage img = screenAt(r.p, r.tl, t, args.opt.value(QStringLiteral("picture"), QStringLiteral("0")).toInt(), &ft);
    if (img.isNull()) return fail(r.tl.pictures.empty() ? QStringLiteral("this recording has no pictures") : QStringLiteral("no picture yet at that time"));
    if (!img.save(file)) return fail(QStringLiteral("cannot write %1").arg(file));
    QJsonObject res{{QStringLiteral("ok"), true}, {QStringLiteral("file"), QFileInfo(file).absoluteFilePath()}, {QStringLiteral("t"), t},
                    {QStringLiteral("picture_t"), ft}, {QStringLiteral("picture_age_s"), t - ft}, {QStringLiteral("width"), img.width()}, {QStringLiteral("height"), img.height()}};
    if (!gJson) out(QStringLiteral("%1: picture from %2 (%3 s before), %4×%5").arg(QFileInfo(file).absoluteFilePath(), clockText(ft - r.tl.start)).arg(t - ft, 0, 'f', 1).arg(img.width()).arg(img.height()));
    if (args.opt.contains(QStringLiteral("after"))) {
        const int k = args.opt.value(QStringLiteral("picture"), QStringLiteral("0")).toInt();
        const BeforeAfter ba = beforeAfter(r.p, r.tl.pictures[size_t(std::clamp(k, 0, int(r.tl.pictures.size()) - 1))], t);
        const QString afile = args.opt.value(QStringLiteral("after"));
        QJsonArray rects;
        if (ba.after.isNull()) {
            res.insert(QStringLiteral("after"), QJsonValue::Null);
            if (!gJson) out(QStringLiteral("after: the screen did not change in the 5 s after that moment"));
        } else {
            QImage marked = ba.after.convertToFormat(QImage::Format_RGB32);
            QPainter pt(&marked);
            pt.setPen(QPen(QColor(0xe0, 0x9a, 0x2a), 3));
            for (const QRect& c : ba.changed) {
                pt.drawRect(c.adjusted(-3, -3, 3, 3));
                rects.append(QJsonArray{c.x(), c.y(), c.width(), c.height()});
            }
            pt.end();
            if (!marked.save(afile)) return fail(QStringLiteral("cannot write %1").arg(afile));
            res.insert(QStringLiteral("after"), QJsonObject{{QStringLiteral("file"), QFileInfo(afile).absoluteFilePath()}, {QStringLiteral("picture_t"), ba.afterT},
                                                            {QStringLiteral("delay_s"), ba.afterT - t}, {QStringLiteral("changed"), rects}});
            if (!gJson) {
                QStringList cs;
                for (const QRect& c : ba.changed) cs << QStringLiteral("%1×%2 at %3,%4").arg(c.width()).arg(c.height()).arg(c.x()).arg(c.y());
                out(QStringLiteral("%1: picture from %2 (%3 s after), changed: %4").arg(QFileInfo(afile).absoluteFilePath(), clockText(ba.afterT - r.tl.start))
                        .arg(ba.afterT - t, 0, 'f', 1).arg(cs.isEmpty() ? QStringLiteral("(first picture)") : cs.join(QStringLiteral(", "))));
            }
        }
    }
    if (gJson) outJson(res);
    return 0;
}

int cmdKeyframes(const QStringList& a) {
    Args args(a, {QStringLiteral("out")});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    const auto keys = keyFrames(r.p, r.tl, r.msgs, args.opt.value(QStringLiteral("out")));
    QJsonArray arr;
    for (const KeyFrame& k : keys) {
        if (gJson) arr.append(QJsonObject{{QStringLiteral("t"), k.t}, {QStringLiteral("rel"), k.t - r.tl.start}, {QStringLiteral("file"), k.file},
                                          {QStringLiteral("reasons"), QJsonArray::fromStringList(k.reasons)}});
        else out(QStringLiteral("%1  %2  %3").arg(clockText(k.t - r.tl.start), 11).arg(k.file.isEmpty() ? QStringLiteral("-") : k.file, k.reasons.join(QStringLiteral("; "))));
    }
    if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("keyframes"), arr}});
    else if (keys.empty()) out(r.tl.pictures.empty() ? QStringLiteral("no pictures in this recording") : QStringLiteral("no key frames (no marks and no changed commands)"));
    return 0;
}

int cmdExport(const QStringList& a) {
    Args args(a, {QStringLiteral("ai")});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    const QString dir = args.opt.value(QStringLiteral("ai"));
    if (dir.isEmpty()) return fail(QStringLiteral("export REC --ai DIR"), 2);
    QString index;
    if (!exportForAi(r.p, dir, &index, &err)) return fail(err);
    if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("index"), QFileInfo(index).absoluteFilePath()}});
    else out(QStringLiteral("written: %1").arg(QFileInfo(index).absoluteFilePath()));
    return 0;
}

int cmdDecode(const QStringList& a) {
    Args args(a, {QStringLiteral("protocol")});
    Rec r;
    QString err;
    if (!openRec(args.pos.value(0), &r, &err)) return fail(err);
    Protocol proto;
    if (!proto.load(args.opt.value(QStringLiteral("protocol")), &err)) return fail(err, 2);
    const bool onlyUnexplained = args.flags.contains(QStringLiteral("unexplained"));
    Coverage cov;
    QJsonArray rows;
    for (const TItem& it : r.tl.rows) {
        const Decoded d = proto.decode(r.p, it, r.tl);
        if (d.total == 0) continue;
        const RowText rt = describe(r.p, it);
        const Event& e = r.tl.event(r.p, it);
        ++cov.messages;
        cov.total += d.total;
        cov.explained += d.explained;
        if (d.message >= 0) ++cov.matched;
        else {
            const QByteArray bytes = e.kind == QLatin1String("usb") ? QByteArray::fromHex(e.str("setup").toLatin1()) + e.bytes() : e.bytes();
            auto& u = cov.unexplained[rt.who.section(QLatin1Char(' '), 0, 2) + QStringLiteral(" ") + (e.kind == QLatin1String("usb") ? e.str("what").section(QLatin1Char(' '), 0, 0) : familyKey(bytes))];
            ++u.first;
            u.second += d.total;
        }
        if (onlyUnexplained && d.message >= 0) continue;
        if (gJson)
            rows.append(QJsonObject{{QStringLiteral("t"), it.t}, {QStringLiteral("rel"), it.t - r.tl.start}, {QStringLiteral("who"), rt.who}, {QStringLiteral("text"), rt.text},
                                    {QStringLiteral("explained"), d.message >= 0}, {QStringLiteral("message"), d.message >= 0 ? proto.messages[size_t(d.message)].name : QString()},
                                    {QStringLiteral("sentence"), d.sentence}, {QStringLiteral("bytes_explained"), d.explained}, {QStringLiteral("bytes"), d.total}});
        else
            out(QStringLiteral("%1  %2  %3").arg(clockText(it.t - r.tl.start), 11).arg(rt.who, -30)
                    .arg(d.message >= 0 ? d.sentence : QStringLiteral("?? ") + rt.text));
    }
    if (gJson) {
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("protocol"), proto.name}, {QStringLiteral("coverage"), cov.toJson()}, {QStringLiteral("rows"), rows}});
        return 0;
    }
    out(QStringLiteral("coverage: %1% of the bytes explained (%2 of %3 messages)").arg(cov.percent(), 0, 'f', 1).arg(cov.matched).arg(cov.messages));
    const QJsonArray un = cov.toJson().value(QStringLiteral("unexplained")).toArray();
    for (int i = 0; i < std::min<int>(10, int(un.size())); ++i) {
        const QJsonObject u = un[i].toObject();
        out(QStringLiteral("  not explained: %1 (%2 messages, %3 bytes)").arg(u.value(QStringLiteral("family")).toString())
                .arg(u.value(QStringLiteral("messages")).toInt()).arg(u.value(QStringLiteral("bytes")).toInt()));
    }
    return 0;
}

int cmdControl(const QString& cmd, const QStringList& args) {
    QJsonObject req{{QStringLiteral("cmd"), cmd}};
    if (cmd == QLatin1String("mark")) req.insert(QStringLiteral("note"), args.join(QLatin1Char(' ')));
    QJsonObject ans;
    QString err;
    if (!controlRequest(req, &ans, &err)) {
        if (cmd == QLatin1String("status")) {
            if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("running"), false}});
            else out(QStringLiteral("no LibreTap is running"));
            return 0;
        }
        return fail(err);
    }
    if (gJson) {
        outJson(ans);
    } else if (!ans.value(QStringLiteral("ok")).toBool()) {
        return fail(ans.value(QStringLiteral("error")).toString());
    } else if (cmd == QLatin1String("mark")) {
        out(QStringLiteral("mark %1 %2").arg(ans.value(QStringLiteral("mark")).toInt()).arg(ans.value(QStringLiteral("note")).toString()));
    } else if (cmd == QLatin1String("sync")) {
        out(QStringLiteral("sync %1").arg(ans.value(QStringLiteral("sync")).toInt()));
    } else {
        const QJsonObject s = ans.value(QStringLiteral("stats")).toObject();
        out(QStringLiteral("%1, %2 s; %3 bytes on line a, %4 on line b, %5 marks, %6 syncs, %7 stills\n%8")
                .arg(ans.value(QStringLiteral("recording")).toBool() ? QStringLiteral("recording") : QStringLiteral("not recording"))
                .arg(ans.value(QStringLiteral("elapsed_s")).toDouble(), 0, 'f', 1)
                .arg(s.value(QStringLiteral("bytes_a")).toInt()).arg(s.value(QStringLiteral("bytes_b")).toInt())
                .arg(ans.value(QStringLiteral("marks")).toInt()).arg(ans.value(QStringLiteral("syncs")).toInt())
                .arg(s.value(QStringLiteral("stills")).toInt()).arg(ans.value(QStringLiteral("project")).toString()));
    }
    return ans.value(QStringLiteral("ok")).toBool() ? 0 : 1;
}

int cmdLogic(QStringList args) {
    auto take = [&](const QString& opt) {
        const int i = args.indexOf(opt);
        if (i < 0 || i + 1 >= args.size()) return QString();
        const QString v = args[i + 1];
        args.remove(i, 2);
        return v;
    };
    const bool now = args.removeAll(QStringLiteral("--now")) > 0;
    const bool falling = args.removeAll(QStringLiteral("--falling")) > 0;
    const QString trig = take(QStringLiteral("--trigger")), window = take(QStringLiteral("--window")), wait = take(QStringLiteral("--wait"));
    const QString namesArg = take(QStringLiteral("--names")), name = take(QStringLiteral("--name")), port = take(QStringLiteral("--port"));
    const QString csv = take(QStringLiteral("--csv")), vcd = take(QStringLiteral("--vcd"));
    if (!args.isEmpty()) return fail(QStringLiteral("unknown argument %1; LibreTapCLI help").arg(args.first()), 2);
    LogicSettings s;
    s.mode = now ? LogicMode::Now : trig.isEmpty() ? LogicMode::Auto : LogicMode::Normal;
    s.channel = trig.isEmpty() ? 0 : trig.toInt() - 1;
    if (!trig.isEmpty() && (s.channel < 0 || s.channel >= kLogicChannels)) return fail(QStringLiteral("--trigger: a channel 1 to 8"), 2);
    s.rising = !falling;
    if (!window.isEmpty()) s.window = window.toDouble() * 1e-6;
    if (s.window <= 0) return fail(QStringLiteral("--window: microseconds"), 2);
    const double waitS = wait.isEmpty() ? 10 : wait.toDouble();
    // the names: given, else the window's
    QStringList names = QSettings(QStringLiteral("LibreTap"), QStringLiteral("LibreTap")).value(QStringLiteral("logic/names")).toStringList();
    while (names.size() < kLogicChannels) names << QStringLiteral("CH%1").arg(names.size() + 1);
    const QStringList given = namesArg.split(QLatin1Char(','));
    for (int c = 0; c < given.size() && c < kLogicChannels && !namesArg.isEmpty(); ++c)
        if (!given[c].trimmed().isEmpty()) names[c] = given[c].trimmed();
    auto report = [&](const LogicCapture& c, const QString& saved) {
        if (!csv.isEmpty()) {
            QFile f(csv);
            if (!f.open(QIODevice::WriteOnly) || f.write(logicCsv(c)) < 0) return fail(QStringLiteral("cannot write %1").arg(csv));
        }
        if (!vcd.isEmpty()) {
            QFile f(vcd);
            if (!f.open(QIODevice::WriteOnly) || f.write(logicVcd(c)) < 0) return fail(QStringLiteral("cannot write %1").arg(vcd));
        }
        if (gJson) {
            QJsonObject o = logicSummaryJson(c);
            o.insert(QStringLiteral("ok"), true);
            o.insert(QStringLiteral("summary"), logicSummaryText(c));
            if (!saved.isEmpty()) o.insert(QStringLiteral("saved"), saved);
            outJson(o);
        } else {
            out(logicSummaryText(c));
            if (!saved.isEmpty()) out(QStringLiteral("saved in %1").arg(saved));
        }
        return 0;
    };
    // the window's board, when its logic view has it open (exports need the samples: done here)
    if (port.isEmpty() && csv.isEmpty() && vcd.isEmpty()) {
        QJsonObject req{{QStringLiteral("cmd"), QStringLiteral("logic")}, {QStringLiteral("wait_s"), waitS}, {QStringLiteral("falling"), falling}};
        if (now) req.insert(QStringLiteral("now"), true);
        else if (!trig.isEmpty()) req.insert(QStringLiteral("trigger"), s.channel + 1);
        if (!window.isEmpty()) req.insert(QStringLiteral("window_us"), s.window * 1e6);
        if (!namesArg.isEmpty()) req.insert(QStringLiteral("names"), QJsonArray::fromStringList(names));
        if (!name.isEmpty()) req.insert(QStringLiteral("name"), name);
        QJsonObject ans;
        QString err;
        if (controlRequest(req, &ans, &err, int(waitS * 1000) + 15000)) {
            if (ans.value(QStringLiteral("ok")).toBool()) {
                if (gJson) outJson(ans);
                else {
                    out(ans.value(QStringLiteral("summary")).toString());
                    if (ans.contains(QStringLiteral("saved"))) out(QStringLiteral("saved in %1").arg(ans.value(QStringLiteral("saved")).toString()));
                }
                return 0;
            }
            const QString e = ans.value(QStringLiteral("error")).toString();
            if (!ans.value(QStringLiteral("not_open")).toBool() && !e.startsWith(QLatin1String("no logic analyser")) && !e.startsWith(QLatin1String("unknown command")))
                return fail(e);
        }
    }
    QString path = port;
    if (path.isEmpty()) {
        const auto boards = listLogicBoards();
        if (boards.empty()) return fail(QStringLiteral("No logic analyser board found (plug it in, or --port P; --port sim for the simulated board)."));
        path = boards.front().path;
    }
    LogicBoard board;
    QString err;
    if (!board.open(path, &err) || !board.waitReady(&err)) return fail(err);
    LogicCapture c;
    if (!board.capture(s, names, &c, &err, int(waitS * 1000))) return fail(err);
    board.close();
    QString saved;
    if (!name.isEmpty()) {
        if (!saveLogicRecording(c, name, &saved, &err)) return fail(err);
    }
    return report(c, saved);
}

int cmdPorts(bool all) {
    QJsonObject c = connectionsJson();
    if (all) {
        QJsonArray every;
        for (const Adapter& a : listAdapters(true)) every.append(a.toJson());
        c.insert(QStringLiteral("all_ports"), every);
    }
    if (gJson) {
        c.insert(QStringLiteral("ok"), true);
        outJson(c);
        return 0;
    }
    for (const QJsonValue& s : c.value(QStringLiteral("sentences")).toArray()) out(s.toString());
    for (const QJsonValue& a : c.value(all ? QStringLiteral("all_ports") : QStringLiteral("adapters")).toArray())
        out(QStringLiteral("  serial  %1  %2").arg(a.toObject().value(QStringLiteral("path")).toString(), a.toObject().value(QStringLiteral("label")).toString()));
    for (const QJsonValue& a : c.value(QStringLiteral("cameras")).toArray())
        out(QStringLiteral("  camera  %1  %2").arg(a.toObject().value(QStringLiteral("id")).toString(), a.toObject().value(QStringLiteral("name")).toString()));
    for (const QJsonValue& a : c.value(QStringLiteral("logic_boards")).toArray())
        out(QStringLiteral("  logic   %1  logic analyser board").arg(a.toObject().value(QStringLiteral("path")).toString()));
    for (const QJsonValue& a : c.value(QStringLiteral("usb_sniffers")).toArray())
        out(QStringLiteral("  usb     %1  USB sniffer (Pico)").arg(a.toObject().value(QStringLiteral("path")).toString()));
    for (const QJsonValue& a : c.value(QStringLiteral("interfaces")).toArray())
        out(QStringLiteral("  network %1").arg(a.toObject().value(QStringLiteral("label")).toString()));
    return 0;
}

int cmdGuess(const QStringList& args) {
    QStringList ports;
    double seconds = 2;
    double wait = 0;
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == QLatin1String("--seconds") && i + 1 < args.size()) seconds = args[++i].toDouble();
        else if (args[i] == QLatin1String("--wait") && i + 1 < args.size()) wait = args[++i].toDouble();
        else ports << args[i];
    }
    if (ports.isEmpty()) return fail(QStringLiteral("guess PORT [PORT] [--wait SECONDS]"), 2);
    QElapsedTimer waited;
    waited.start();
    BaudGuess g;
    for (;;) {   // --wait: sweep again until something arrives
        g = guessBaudChecked(ports, seconds, [](int b) {
            if (!gJson) std::fprintf(stderr, "listening at %d baud…\n", b);
        });
        if (g.baud || waited.elapsed() / 1000.0 >= wait || gStop) break;
        if (!gJson) std::fprintf(stderr, "%s; listening again (%.0f s left)\n", g.noise ? "only noise so far" : "nothing yet",
                                 wait - waited.elapsed() / 1000.0);
    }
    if (gJson) {
        QJsonObject o = g.toJson();
        o.insert(QStringLiteral("ok"), g.baud != 0);
        outJson(o);
    } else {
        for (const auto& r : g.rows)
            out(QStringLiteral("%1 baud: %2 bytes, %3% text %4 %5").arg(r.baud, 7).arg(r.bytes, 6).arg(int(r.text * 100), 3)
                    .arg(r.look.noise() ? QStringLiteral("noise") : r.bytes ? r.look.format() : QStringLiteral("   "), 5)
                    .arg(textView(r.sample)));
        out(g.sentence);
        if (!g.leadSentence.isEmpty()) out(g.leadSentence);
    }
    return g.baud ? 0 : 1;
}

QJsonObject sessionSummary(const ProjectSession& ps) {
    const Session& s = ps.session;
    return {{QStringLiteral("name"), s.name()},
            {QStringLiteral("folder"), s.folder},
            {QStringLiteral("recorder"), s.recorder()},
            {QStringLiteral("host"), s.meta.value(QStringLiteral("host"))},
            {QStringLiteral("started"), s.meta.value(QStringLiteral("started"))},
            {QStringLiteral("seconds"), s.end() - s.start()},
            {QStringLiteral("data"), s.count(QStringLiteral("data"))},
            {QStringLiteral("marks"), s.count(QStringLiteral("mark"))},
            {QStringLiteral("syncs"), s.count(QStringLiteral("sync"))},
            {QStringLiteral("frames"), s.count(QStringLiteral("frame"))},
            {QStringLiteral("offset"), ps.offset},
            {QStringLiteral("drift"), ps.drift},
            {QStringLiteral("how"), ps.how},
            {QStringLiteral("cut_off"), s.cutOff},
            {QStringLiteral("bad_lines"), s.badLines},
            {QStringLiteral("notes"), QJsonArray::fromStringList(s.notes)}};
}

void printPicture(const QJsonObject& o) {
    out(QStringLiteral("Camera: %1, %2 × %3").arg(o.value(QStringLiteral("camera")).toString()).arg(o.value(QStringLiteral("width")).toInt())
            .arg(o.value(QStringLiteral("height")).toInt()));
    const QJsonObject reg = o.value(QStringLiteral("region")).toObject();
    const QJsonArray box = reg.value(QStringLiteral("box")).toArray();
    const QString mode = reg.value(QStringLiteral("mode")).toString();
    QString where = box.size() == 4 ? QStringLiteral("at %1 %, %2 %, %3 % × %4 % of the picture").arg(box[0].toDouble() * 100, 0, 'f', 0)
                                          .arg(box[1].toDouble() * 100, 0, 'f', 0).arg(box[2].toDouble() * 100, 0, 'f', 0).arg(box[3].toDouble() * 100, 0, 'f', 0)
                                    : QStringLiteral("whole picture");
    out(QStringLiteral("Screen: %1 (%2)").arg(where, mode == QLatin1String("auto") ? QStringLiteral("found automatically")
                                                     : mode == QLatin1String("manual") ? QStringLiteral("drawn") : QStringLiteral("whole picture chosen")));
    const QJsonObject r = o.value(QStringLiteral("readability")).toObject();
    out(QStringLiteral("Picture: %1 (score %2; sharpness %3, contrast %4, burnt out %5 %)").arg(r.value(QStringLiteral("verdict")).toString())
            .arg(r.value(QStringLiteral("score")).toInt()).arg(r.value(QStringLiteral("sharpness")).toDouble()).arg(r.value(QStringLiteral("contrast")).toDouble())
            .arg(r.value(QStringLiteral("clipped")).toDouble() * 100, 0, 'f', 1));
    const QJsonArray cs = o.value(QStringLiteral("controls")).toArray();
    if (cs.isEmpty()) out(QStringLiteral("Settings: none that LibreTap can change on this camera"));
    else out(QStringLiteral("Settings:"));
    for (const QJsonValue& v : cs) {
        const QJsonObject c = v.toObject();
        QString val = QString::number(c.value(QStringLiteral("value")).toInt());
        const QString vt = c.value(QStringLiteral("value_text")).toString();
        if (!vt.isEmpty()) val += QStringLiteral(" (%1)").arg(vt);
        out(QStringLiteral("  %1 %2 = %3   default %4, range %5–%6%7").arg(c.value(QStringLiteral("label")).toString(), -26)
                .arg(c.value(QStringLiteral("name")).toString(), -18).arg(val).arg(c.value(QStringLiteral("default")).toInt())
                .arg(c.value(QStringLiteral("min")).toInt()).arg(c.value(QStringLiteral("max")).toInt())
                .arg(c.value(QStringLiteral("inactive")).toBool() ? QStringLiteral("; no effect in this mode") : QString()));
    }
    const QString last = o.value(QStringLiteral("last_optimise")).toString();
    if (!last.isEmpty()) out(QStringLiteral("Last Optimise: %1").arg(last));
    if (o.contains(QStringLiteral("still"))) out(QStringLiteral("Saved: %1").arg(o.value(QStringLiteral("still")).toString()));
}

int cmdCamera(QStringList args) {
    QString id;
    if (const int i = args.indexOf(QStringLiteral("--id")); i >= 0 && i + 1 < args.size()) {
        id = args[i + 1];
        args.remove(i, 2);
    }
    QJsonObject req{{QStringLiteral("cmd"), QStringLiteral("camera")}};
    const QString sub = args.value(0);
    if (sub == QLatin1String("set")) {
        QJsonObject set;
        for (const QString& a : args.mid(1)) {
            const int eq = a.indexOf(QLatin1Char('='));
            bool ok = false;
            const int v = eq > 0 ? a.mid(eq + 1).toInt(&ok) : 0;
            if (!ok) return fail(QStringLiteral("camera set NAME=VALUE (whole numbers), e.g. camera set exposure_auto=1 exposure=120"), 2);
            set.insert(a.left(eq), v);
        }
        if (set.isEmpty()) return fail(QStringLiteral("camera set NAME=VALUE…"), 2);
        req.insert(QStringLiteral("set"), set);
    } else if (sub == QLatin1String("reset")) {
        req.insert(QStringLiteral("reset"), true);
    } else if (sub == QLatin1String("optimise") || sub == QLatin1String("optimize")) {
        req.insert(QStringLiteral("optimise"), true);
    } else if (sub == QLatin1String("still")) {
        if (args.size() < 2) return fail(QStringLiteral("camera still FILE.jpg"), 2);
        req.insert(QStringLiteral("still"), QFileInfo(args[1]).absoluteFilePath());
    } else if (sub == QLatin1String("region")) {
        const QString a = args.value(1);
        if (a == QLatin1String("auto") || a == QLatin1String("whole")) req.insert(QStringLiteral("region"), a);
        else {
            const QStringList n = a.split(QLatin1Char(','));
            if (n.size() != 4) return fail(QStringLiteral("camera region auto|whole|X,Y,W,H (fractions 0..1)"), 2);
            req.insert(QStringLiteral("region"), QJsonArray{n[0].toDouble(), n[1].toDouble(), n[2].toDouble(), n[3].toDouble()});
        }
    } else if (!sub.isEmpty()) {
        return fail(QStringLiteral("camera [set|reset|optimise|still|region]"), 2);
    }
    // the running LibreTap's camera, if there is one
    QJsonObject ans;
    QString err;
    if (id.isEmpty() && controlRequest(req, &ans, &err, 30000)) {
        if (!ans.value(QStringLiteral("ok")).toBool()) return fail(ans.value(QStringLiteral("error")).toString());
    } else {
        if (id.isEmpty()) {
            const auto list = Camera::list();
            if (list.empty()) return fail(QStringLiteral("no camera found"));
            id = list.front().id;
        }
        CameraFeed feed;
        feed.setAutoOptimise(false);   // a status or a setting: nothing changes by itself
        QEventLoop loop;
        QString camErr;
        QObject::connect(&feed, &CameraFeed::failed, &loop, [&](const QString& e) { camErr = e, loop.quit(); });
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &loop, [&] { if (feed.readability().valid && !feed.optimising()) loop.quit(); });
        QTimer::singleShot(30000, &loop, &QEventLoop::quit);
        feed.open(id);
        QTimer::singleShot(2500, &loop, [&] { poll.start(200); });   // after the first measurements (and Optimise, if it runs)
        loop.exec();
        if (!camErr.isEmpty()) return fail(QStringLiteral("camera: ") + camErr);
        if (!feed.readability().valid) return fail(QStringLiteral("camera: %1 sent no picture").arg(id));
        ans = cameraCommand(&feed, req);
        feed.close();
        if (!ans.value(QStringLiteral("ok")).toBool()) return fail(ans.value(QStringLiteral("error")).toString());
    }
    if (gJson) outJson(ans);
    else printPicture(ans);
    return 0;
}

int cmdTick(const QStringList& args) {
    if (args.value(0) == QLatin1String("copy")) {
        if (args.size() < 2) return fail(QStringLiteral("usage: LibreTapCLI tick copy FOLDER"), 2);
        QStringList copied;
        QString err;
        if (!copyTick(args[1], &copied, &err)) return fail(err);
        if (gJson) {
            outJson({{QStringLiteral("ok"), true}, {QStringLiteral("folder"), QDir(args[1]).absoluteFilePath(QStringLiteral("Tick"))},
                     {QStringLiteral("files"), QJsonArray::fromStringList(copied)}});
        } else {
            for (const QString& f : copied) out(QStringLiteral("copied %1").arg(f));
            out(QStringLiteral("On the old PC: run Tick.exe (Windows) or ./tick (Linux) from that folder; read SAFETY.md first."));
        }
        return 0;
    }
    if (!args.isEmpty()) return fail(QStringLiteral("usage: LibreTapCLI tick [copy FOLDER]"), 2);
    const QString d = bundledTickDir();
    if (gJson) {
        outJson({{QStringLiteral("ok"), !d.isEmpty()}, {QStringLiteral("folder"), d}, {QStringLiteral("files"), QJsonArray::fromStringList(bundledTickFiles())}});
    } else if (d.isEmpty()) {
        return fail(QStringLiteral("this LibreTap has no Tick inside; download Tick from https://github.com/ohlincha/libretap/releases"));
    } else {
        out(QStringLiteral("Tick is in %1: %2").arg(d, bundledTickFiles().join(QStringLiteral(", "))));
        out(QStringLiteral("LibreTapCLI tick copy FOLDER  puts it on a USB stick for the old PC."));
    }
    return d.isEmpty() ? 1 : 0;
}

int cmdSessions() {
    const QString ws = workspaceDir();
    QJsonArray arr;
    QDir d(ws);
    for (const QString& n : d.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        Project p;
        if (!Project::load(d.filePath(n), &p, nullptr)) continue;
        QJsonArray ss;
        for (const ProjectSession& s : p.sessions) ss.append(sessionSummary(s));
        arr.append(QJsonObject{{QStringLiteral("name"), n}, {QStringLiteral("folder"), d.filePath(n)}, {QStringLiteral("project"), p.isSaved()},
                               {QStringLiteral("seconds"), p.end() - p.start()}, {QStringLiteral("sessions"), ss}});
    }
    if (gJson) {
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("workspace"), ws}, {QStringLiteral("recordings"), arr}});
        return 0;
    }
    out(QStringLiteral("recordings in %1:").arg(ws));
    if (arr.isEmpty()) out(QStringLiteral("  (none yet)"));
    for (const QJsonValue& v : arr) {
        const QJsonObject o = v.toObject();
        out(QStringLiteral("  %1  %2").arg(o.value(QStringLiteral("name")).toString(), -28).arg(clockText(o.value(QStringLiteral("seconds")).toDouble(), false)));
        for (const QJsonValue& s : o.value(QStringLiteral("sessions")).toArray()) {
            const QJsonObject so = s.toObject();
            out(QStringLiteral("      %1  %2: %3 traffic, %4 marks, %5 pictures")
                    .arg(so.value(QStringLiteral("name")).toString(), so.value(QStringLiteral("recorder")).toString())
                    .arg(so.value(QStringLiteral("data")).toInt()).arg(so.value(QStringLiteral("marks")).toInt()).arg(so.value(QStringLiteral("frames")).toInt()));
        }
    }
    return 0;
}

int cmdShow(const QStringList& args) {
    QString target;
    bool hex = false, frames = false;
    for (const QString& a : args) {
        if (a == QLatin1String("--hex")) hex = true;
        else if (a == QLatin1String("--frames")) frames = true;
        else target = a;
    }
    const QString path = resolve(target.isEmpty() ? QStringLiteral("latest") : target);
    if (path.isEmpty()) return fail(noRecording(target));
    Project p;
    QString err;
    if (!Project::load(path, &p, &err)) return fail(err);
    Timeline tl;
    tl.build(p);
    if (gJson) {
        QJsonArray ss, rows;
        for (const ProjectSession& s : p.sessions) ss.append(sessionSummary(s));
        for (const TItem& it : tl.rows) {
            const RowText r = describe(p, it);
            const Event& e = tl.event(p, it);
            QJsonObject o{{QStringLiteral("t"), it.t}, {QStringLiteral("rel"), it.t - tl.start}, {QStringLiteral("session"), it.s},
                          {QStringLiteral("kind"), e.kind}, {QStringLiteral("who"), r.who}, {QStringLiteral("text"), r.text}};
            if (!e.o.value(QStringLiteral("hex")).toString().isEmpty()) o.insert(QStringLiteral("hex"), e.o.value(QStringLiteral("hex")));
            rows.append(o);
        }
        QJsonArray pics;
        for (const Picture& pic : tl.pictures) {
            QJsonArray fr;
            if (frames)
                for (const TItem& f : pic.frames)
                    fr.append(QJsonObject{{QStringLiteral("t"), f.t}, {QStringLiteral("rel"), f.t - tl.start},
                                          {QStringLiteral("file"), QDir(p.sessions[f.s].session.folder).filePath(tl.event(p, f).str("file"))},
                                          {QStringLiteral("full"), tl.event(p, f).o.value(QStringLiteral("full")).toBool(true)}});
            QJsonObject po{{QStringLiteral("label"), pic.label}, {QStringLiteral("kind"), pic.kind}, {QStringLiteral("count"), int(pic.frames.size())}};
            if (frames) po.insert(QStringLiteral("frames"), fr);
            pics.append(po);
        }
        outJson({{QStringLiteral("ok"), true}, {QStringLiteral("folder"), path}, {QStringLiteral("start"), tl.start},
                 {QStringLiteral("sessions"), ss}, {QStringLiteral("pictures"), pics}, {QStringLiteral("rows"), rows}});
        return 0;
    }
    out(QStringLiteral("%1: %2 session(s), %3, starts %4").arg(p.name).arg(p.sessions.size()).arg(clockText(tl.end - tl.start)).arg(isoLocal(tl.start)));
    for (const ProjectSession& s : p.sessions) {
        QStringList src;
        for (const QJsonValue& v : s.session.sources()) src << v.toObject().value(QStringLiteral("label")).toString();
        out(QStringLiteral("  %1 (%2): %3; clock %4%5")
                .arg(s.session.name(), s.session.recorder(), src.join(QStringLiteral(", ")), s.how,
                     s.how == QLatin1String("reference") ? QString() : QStringLiteral(" offset %1 s drift %2 ppm").arg(s.offset, 0, 'f', 3).arg(s.drift * 1e6, 0, 'f', 1)));
        if (s.session.cutOff) out(QStringLiteral("  (its last line was cut off and is ignored)"));
        for (const QString& n : s.session.notes) out(QStringLiteral("  %1").arg(n));
    }
    for (const TItem& it : tl.rows) {
        const RowText r = describe(p, it);
        const Event& e = tl.event(p, it);
        const double rel = it.t - tl.start;
        if (e.kind == QLatin1String("mark") || e.kind == QLatin1String("sync"))
            out(QStringLiteral("--- %1 at %2  %3").arg(r.who.toLower(), clockText(rel), e.kind == QLatin1String("mark") ? r.text : QString()));
        else {
            QString text = r.text;
            if (text.size() > 300)   // a start-up backlog or a burst: one line, not a megabyte
                text = text.left(300) + QStringLiteral(" … (%1 bytes in this piece; --hex or --json shows all)").arg(e.bytes().size());
            out(QStringLiteral("%1  %2  %3").arg(clockText(rel), 11).arg(r.who, -24).arg(text));
        }
        if (hex && !r.hex.isEmpty()) out(QStringLiteral("%1%2").arg(QString(39, QLatin1Char(' ')), r.hex));
    }
    for (const Picture& pic : tl.pictures) {
        out(QStringLiteral("pictures: %1, %2 frames").arg(pic.label).arg(pic.frames.size()));
        if (frames)
            for (const TItem& f : pic.frames)
                out(QStringLiteral("%1  %2").arg(clockText(f.t - tl.start), 11).arg(QDir(p.sessions[f.s].session.folder).filePath(tl.event(p, f).str("file"))));
    }
    return 0;
}

bool loadSession(const QString& x, Session* s, QString* err) {
    const QString path = resolve(x);
    if (path.isEmpty()) {
        *err = gZipError.isEmpty() ? QStringLiteral("no session %1").arg(x) : gZipError;
        return false;
    }
    return Session::load(path, s, err);
}

void printMatch(const MatchResult& m) {
    if (gJson) {
        outJson(m.toJson());
        return;
    }
    out(m.message);
    if (m.matches && !m.ok)
        out(QStringLiteral("rejected candidate: offset %1 s, %2 of %3 pieces, confidence %4% (not used)")
                .arg(m.offset, 0, 'f', 4).arg(m.matches).arg(m.probes).arg(int(m.confidence * 100)));
    else if (m.matches && m.method != QLatin1String("manual"))
        out(QStringLiteral("offset %1 s, drift %2 ppm, %3 of %4 pieces, residual %5 ms, confidence %6%, read lag %7 ms")
                .arg(m.offset, 0, 'f', 4).arg(m.drift * 1e6, 0, 'f', 2).arg(m.matches).arg(m.probes)
                .arg(m.residual * 1000, 0, 'f', 2).arg(int(m.confidence * 100)).arg(m.readLag * 1000, 0, 'f', 1));
}

// rename the serial tap's sides afterwards (raw bytes and a/b directions stay): the names, and "pc", the line that is
// the PC's, which the analysis goes by (names of one's own need not say it)
int cmdRelabel(const QStringList& args) {
    QString target, names;
    bool swap = false;
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == QLatin1String("--swap")) swap = true;
        else if (args[i] == QLatin1String("--names") && i + 1 < args.size()) names = args[++i];
        else target = args[i];
    }
    const QStringList n = names.split(QLatin1Char(','));
    if (swap == !names.isEmpty() || (!swap && (n.size() != 2 || n[0].trimmed().isEmpty() || n[1].trimmed().isEmpty())))
        return fail(QStringLiteral("relabel REC --names A,B (line a first, comma, no space) or relabel REC --swap"), 2);
    const QString path = resolve(target.isEmpty() ? QStringLiteral("latest") : target);
    if (path.isEmpty()) return fail(noRecording(target));
    Project p;
    QString err;
    if (!Project::load(path, &p, &err)) return fail(err);
    int changed = 0;
    for (const ProjectSession& ps : p.sessions) {
        QFile f(QDir(ps.session.folder).filePath(QStringLiteral("session.json")));
        if (!f.open(QIODevice::ReadOnly)) continue;
        QJsonObject meta = QJsonDocument::fromJson(f.readAll()).object();
        f.close();
        QJsonArray srcs = meta.value(QStringLiteral("sources")).toArray();
        bool any = false;
        for (int i = 0; i < srcs.size(); ++i) {
            QJsonObject src = srcs[i].toObject();
            if (!src.contains(QStringLiteral("names"))) continue;
            QJsonObject nm = src.value(QStringLiteral("names")).toObject();
            const QString a = nm.value(QStringLiteral("a")).toString(QStringLiteral("PC")), b = nm.value(QStringLiteral("b")).toString(QStringLiteral("Instrument"));
            nm.insert(QStringLiteral("a"), swap ? b : n[0].trimmed());
            nm.insert(QStringLiteral("b"), swap ? a : n[1].trimmed());
            if (src.value(QStringLiteral("kind")).toString() == QLatin1String("serial-tap")) {
                // names that do not say it must not settle it: only what was known already is kept
                const int says = swap ? -1 : pcByNames(n[0], n[1]);
                const bool pcB = swap ? !pcIsLineB(src) : says >= 0 ? says == 1 : pcIsLineB(src);
                if (swap || says >= 0 || pcB) src.insert(QStringLiteral("pc"), pcB ? QStringLiteral("b") : QStringLiteral("a"));
            }
            src.insert(QStringLiteral("names"), nm);
            srcs[i] = src;
            any = true;
            out(QStringLiteral("%1: line a \"%2\" → \"%3\", line b \"%4\" → \"%5\"").arg(ps.session.name(), a, nm.value(QStringLiteral("a")).toString(), b,
                                                                                       nm.value(QStringLiteral("b")).toString()));
        }
        if (!any) continue;
        meta.insert(QStringLiteral("sources"), srcs);
        if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return fail(QStringLiteral("cannot write %1").arg(f.fileName()));
        f.write(QJsonDocument(meta).toJson(QJsonDocument::Indented));
        ++changed;
    }
    if (!changed) return fail(QStringLiteral("no serial tap in %1: nothing to rename").arg(path));
    return 0;
}

// follow a recording as it grows: new messages at once, known ones folded into counts
int cmdTail(const QStringList& args) {
    QString target;
    int sinceMark = -1;
    bool all = false;
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == QLatin1String("--all")) all = true;
        else if (args[i] == QLatin1String("--since-mark") && i + 1 < args.size()) sinceMark = args[++i].toInt();
        else target = args[i];
    }
    const QString path = resolve(target.isEmpty() ? QStringLiteral("latest") : target);
    if (path.isEmpty()) return fail(noRecording(target));
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);
    size_t shown = 0;
    bool first = true;
    std::map<QString, int> seen, folded;
    QElapsedTimer lastFold;
    lastFold.start();
    if (!gJson) err_(QStringLiteral("following %1 (Ctrl-C to stop)").arg(path));
    while (!gStop) {
        Project p;
        QString err;
        if (Project::load(path, &p, &err)) {
            Timeline tl;
            tl.build(p);
            size_t from = shown;
            if (first) {   // where to begin: the given mark, or now
                from = tl.rows.size();
                if (sinceMark >= 0)
                    for (size_t i = 0; i < tl.rows.size(); ++i) {
                        const Event& e = tl.event(p, tl.rows[i]);
                        if (e.kind == QLatin1String("mark") && e.o.value(QStringLiteral("n")).toInt() >= sinceMark) { from = i; break; }
                    }
                first = false;
            }
            for (size_t i = from; i < tl.rows.size(); ++i) {
                const TItem& it = tl.rows[i];
                const RowText r = describe(p, it);
                const Event& e = tl.event(p, it);
                const double rel = it.t - tl.start;
                QString text = r.text.size() > 300 ? r.text.left(300) + QStringLiteral(" … (%1 bytes)").arg(e.bytes().size()) : r.text;
                const bool data = e.kind == QLatin1String("data") || e.kind == QLatin1String("usb");
                const QString key = r.who + QLatin1Char('\t') + r.text;
                if (data && !all && seen[key]++) {
                    ++folded[r.who + QStringLiteral(" \"") + text.left(60) + QLatin1Char('"')];
                    continue;
                }
                if (gJson)
                    outJson({{QStringLiteral("rel"), rel}, {QStringLiteral("kind"), e.kind}, {QStringLiteral("who"), r.who}, {QStringLiteral("text"), r.text},
                             {QStringLiteral("hex"), e.o.value(QStringLiteral("hex"))}});
                else if (e.kind == QLatin1String("mark") || e.kind == QLatin1String("sync"))
                    out(QStringLiteral("--- %1 at %2  %3").arg(r.who.toLower(), clockText(rel), e.kind == QLatin1String("mark") ? r.text : QString()));
                else
                    out(QStringLiteral("%1  %2  %3").arg(clockText(rel), 11).arg(r.who, -24).arg(text));
            }
            shown = tl.rows.size();
        }
        if (!folded.empty() && lastFold.elapsed() > 10000) {
            std::vector<std::pair<int, QString>> v;
            int total = 0;
            for (const auto& [k, c] : folded) v.emplace_back(c, k), total += c;
            std::sort(v.rbegin(), v.rend());
            QStringList l;
            for (size_t i = 0; i < v.size() && i < 4; ++i) l << QStringLiteral("%1 ×%2").arg(v[i].second).arg(v[i].first);
            if (v.size() > 4) l << QStringLiteral("%1 other kinds").arg(v.size() - 4);
            if (!gJson) out(QStringLiteral("            (%1 repeats of known messages: %2)").arg(total).arg(l.join(QStringLiteral(", "))));
            folded.clear();
            lastFold.restart();
        }
        for (int i = 0; i < 10 && !gStop; ++i) QThread::msleep(100);
    }
    return 0;
}

int cmdMatch(const QStringList& args) {
    QStringList names;
    bool save = false;
    for (const QString& a : args) {
        if (a == QLatin1String("--save")) save = true;
        else names << a;
    }
    if (names.size() != 2) return fail(QStringLiteral("match A B: two sessions"), 2);
    QString err;
    if (save) {   // both in one project: store the result there
        Project p;
        if (!Project::load(resolve(names[1]), &p, &err)) return fail(err);
        int ia = -1, ib = -1;
        for (int i = 0; i < int(p.sessions.size()); ++i) {
            if (p.sessions[i].session.folder == QDir(resolve(names[0])).absolutePath()) ia = i;
            if (p.sessions[i].session.folder == QDir(resolve(names[1])).absolutePath()) ib = i;
        }
        if (ia < 0 || ib < 0 || !p.isSaved()) return fail(QStringLiteral("--save needs two sessions of the same recording"));
        const MatchResult m = matchInProject(p, ia, ib);
        if (m.ok && !p.save(&err)) return fail(err);
        printMatch(m);
        return m.ok ? 0 : 1;
    }
    Session a, b;
    if (!loadSession(names[0], &a, &err) || !loadSession(names[1], &b, &err)) return fail(err);
    resolveSides({&a, &b});
    const MatchResult m = matchSessions(a, b);
    printMatch(m);
    return m.ok ? 0 : 1;
}

int cmdImport(const QStringList& argsIn) {
    QStringList args = argsIn;
    bool haveOffset = false;
    double offset = 0;
    if (const int k = args.indexOf(QStringLiteral("--offset")); k >= 0) {
        bool ok = false;
        if (k + 1 < args.size()) offset = args[k + 1].toDouble(&ok);
        if (!ok) return fail(QStringLiteral("--offset needs a number of seconds (the session's clock + offset = the recording's)"), 2);
        haveOffset = true;
        args.remove(k, 2);
    }
    if (args.size() != 2) return fail(QStringLiteral("import RECORDING SESSION-FOLDER-OR-ZIP [--offset SECONDS]"), 2);
    Project p;
    QString err;
    if (!Project::load(resolve(args[0]), &p, &err)) return fail(err);
    if (!p.isSaved()) return fail(QStringLiteral("%1 is not a recording folder").arg(args[0]));
    int idx = -1;
    QTemporaryDir unpacked;   // a ZIP: addSession copies the session into the recording
    if (args[1].endsWith(QLatin1String(".zip"), Qt::CaseInsensitive) && QFileInfo(args[1]).isFile()) {
        args[1] = openZip(args[1], unpacked.path(), &err);
        if (args[1].isEmpty()) return fail(err);
    }
    if (!p.addSession(args[1], &err, &idx)) return fail(err);
    const MatchResult m = idx <= 0 ? MatchResult{} : haveOffset ? setOffsetInProject(p, 0, idx, offset) : matchInProject(p, 0, idx);
    if (!p.save(&err)) return fail(err);
    if (gJson) {
        QJsonObject o = m.toJson();
        o.insert(QStringLiteral("ok"), true);
        o.insert(QStringLiteral("matched"), m.ok);
        o.insert(QStringLiteral("session"), p.absolutePath(p.sessions[idx]));
        outJson(o);
    } else {
        out(QStringLiteral("added %1").arg(p.absolutePath(p.sessions[idx])));
        if (idx > 0) printMatch(m);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    QStringList raw;
    for (int i = 1; i < argc; ++i) raw << QString::fromLocal8Bit(argv[i]);
    gJson = raw.removeAll(QStringLiteral("--json")) > 0;
    const QString cmd = raw.isEmpty() ? QString() : raw.takeFirst();
    // recording draws (the demo camera) and encodes JPEG: a GUI application without a display
    std::unique_ptr<QCoreApplication> app;
    if (cmd == QLatin1String("record") || cmd == QLatin1String("camera")) {
        if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) qputenv("QT_QPA_PLATFORM", "offscreen");
        app = std::make_unique<QGuiApplication>(argc, argv);
    } else {
        app = std::make_unique<QCoreApplication>(argc, argv);
    }
    QCoreApplication::setOrganizationName(QStringLiteral("LibreTap"));
    QCoreApplication::setApplicationName(QStringLiteral("LibreTap"));
    QCoreApplication::setApplicationVersion(QStringLiteral(LIBRETAP_VERSION));
    if (cmd.isEmpty() || cmd == QLatin1String("help") || cmd == QLatin1String("--help") || cmd == QLatin1String("-h")) {
        std::fputs(kUsage, stdout);
        return cmd.isEmpty() ? 2 : 0;
    }
    if (cmd == QLatin1String("--version") || cmd == QLatin1String("version")) {
        out(recorderName());
        return 0;
    }
    if (cmd == QLatin1String("record")) return cmdRecord(raw);
    if (cmd == QLatin1String("status") || cmd == QLatin1String("mark") || cmd == QLatin1String("sync") || cmd == QLatin1String("stop") ||
        cmd == QLatin1String("start"))
        return cmdControl(cmd, raw);
    if (cmd == QLatin1String("ports")) return cmdPorts(raw.contains(QStringLiteral("--all")));
    if (cmd == QLatin1String("cameras")) {
        QJsonArray arr;
        for (const CameraInfo& c : Camera::list(true)) arr.append(QJsonObject{{QStringLiteral("id"), c.id}, {QStringLiteral("name"), c.name}});
        if (gJson) outJson({{QStringLiteral("ok"), true}, {QStringLiteral("cameras"), arr}});
        else
            for (const QJsonValue& v : arr) out(QStringLiteral("%1  %2").arg(v.toObject().value(QStringLiteral("id")).toString(), v.toObject().value(QStringLiteral("name")).toString()));
        return 0;
    }
    if (cmd == QLatin1String("guess")) return cmdGuess(raw);
    if (cmd == QLatin1String("logic")) return cmdLogic(raw);
    if (cmd == QLatin1String("sessions")) return cmdSessions();
    if (cmd == QLatin1String("tick")) return cmdTick(raw);
    if (cmd == QLatin1String("camera")) return cmdCamera(raw);
    if (cmd == QLatin1String("show")) return cmdShow(raw);
    if (cmd == QLatin1String("match")) return cmdMatch(raw);
    if (cmd == QLatin1String("relabel")) return cmdRelabel(raw);
    if (cmd == QLatin1String("tail")) return cmdTail(raw);
    if (cmd == QLatin1String("import")) return cmdImport(raw);
    if (cmd == QLatin1String("decode-usb")) return cmdDecodeUsb(raw);
    if (cmd == QLatin1String("pcap")) return cmdPcap(raw);
    if (cmd == QLatin1String("import-usbpcap")) return cmdImportUsbPcap(raw);
    if (cmd == QLatin1String("exchanges")) return cmdExchanges(raw);
    if (cmd == QLatin1String("diff")) return cmdDiff(raw);
    if (cmd == QLatin1String("hints")) return cmdHints(raw);
    if (cmd == QLatin1String("grep")) return cmdGrep(raw);
    if (cmd == QLatin1String("stats")) return cmdStats(raw);
    if (cmd == QLatin1String("screen")) return cmdScreen(raw);
    if (cmd == QLatin1String("keyframes")) return cmdKeyframes(raw);
    if (cmd == QLatin1String("export")) return cmdExport(raw);
    if (cmd == QLatin1String("decode")) return cmdDecode(raw);
    return fail(QStringLiteral("unknown command %1; LibreTapCLI help").arg(cmd), 2);
}
