#include "logic.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <map>

#include "project.h"
#include "session.h"
#include "util.h"

namespace lt {

QString LogicCapture::name(int ch) const {
    const QString n = ch < names.size() ? names[ch].trimmed() : QString();
    return n.isEmpty() ? QStringLiteral("CH%1").arg(ch + 1) : n;
}

QJsonObject LogicCapture::meta() const {
    QJsonArray chans;
    for (int c = 0; c < kLogicChannels; ++c)
        chans.append(QJsonObject{{QStringLiteral("bit"), c}, {QStringLiteral("name"), name(c)}, {QStringLiteral("shown"), bool((enabled >> c) & 1)}});
    QJsonObject o{{QStringLiteral("format"), QStringLiteral("libretap-logic")},
                  {QStringLiteral("version"), 1},
                  {QStringLiteral("samples"), count()},
                  {QStringLiteral("rate_hz"), rate},
                  {QStringLiteral("trigger_index"), trigger},
                  {QStringLiteral("valid_from"), validFrom},
                  {QStringLiteral("triggered"), triggered},
                  {QStringLiteral("trigger"), triggerText},
                  {QStringLiteral("t"), t},
                  {QStringLiteral("board"), board},
                  {QStringLiteral("port"), port},
                  {QStringLiteral("channels"), chans}};
    if (simulated) o.insert(QStringLiteral("simulated"), true);
    return o;
}

bool LogicCapture::fromMeta(const QJsonObject& m, LogicCapture* out) {
    if (m.value(QStringLiteral("format")).toString() != QLatin1String("libretap-logic")) return false;
    out->rate = m.value(QStringLiteral("rate_hz")).toDouble(100e6);
    out->trigger = m.value(QStringLiteral("trigger_index")).toInt();
    out->validFrom = m.value(QStringLiteral("valid_from")).toInt();
    out->triggered = m.value(QStringLiteral("triggered")).toBool();
    out->triggerText = m.value(QStringLiteral("trigger")).toString();
    out->t = m.value(QStringLiteral("t")).toDouble();
    out->board = m.value(QStringLiteral("board")).toString();
    out->port = m.value(QStringLiteral("port")).toString();
    out->simulated = m.value(QStringLiteral("simulated")).toBool();
    out->names.clear();
    out->enabled = 0;
    for (int c = 0; c < kLogicChannels; ++c) out->names << QStringLiteral("CH%1").arg(c + 1);
    for (const QJsonValue& v : m.value(QStringLiteral("channels")).toArray()) {
        const int b = v.toObject().value(QStringLiteral("bit")).toInt(-1);
        if (b < 0 || b >= kLogicChannels) continue;
        out->names[b] = v.toObject().value(QStringLiteral("name")).toString(out->names[b]);
        if (v.toObject().value(QStringLiteral("shown")).toBool(true)) out->enabled |= quint8(1u << b);
    }
    return out->rate > 0;
}

int logicValidFrom(const QByteArray& s, int trigger) {
    const int limit = std::min<int>(trigger, int(s.size()));
    int z = 0;
    while (z < limit && s[z] == 0) ++z;
    return z >= 2 ? z : 0;
}

std::vector<int> logicEdges(const LogicCapture& c, int ch) {
    std::vector<int> e;
    const int n = c.count();
    const auto* d = reinterpret_cast<const quint8*>(c.samples.constData());
    const quint8 m = quint8(1u << ch);
    for (int i = std::max(1, c.validFrom + 1); i < n; ++i)
        if ((d[i] ^ d[i - 1]) & m) e.push_back(i);
    return e;
}

namespace {
QString num3(double v) {   // three significant digits, trailing zeros dropped
    const int dec = v >= 100 ? 0 : v >= 10 ? 1 : 2;
    QString s = QString::number(v, 'f', dec);
    if (s.contains(QLatin1Char('.'))) {
        while (s.endsWith(QLatin1Char('0'))) s.chop(1);
        if (s.endsWith(QLatin1Char('.'))) s.chop(1);
    }
    return s;
}
}  // namespace

QString timeText(double s) {
    const double a = std::fabs(s);
    if (a < 1e-6) return num3(s * 1e9) + QStringLiteral(" ns");
    if (a < 1e-3) return num3(s * 1e6) + QStringLiteral(" µs");
    if (a < 1) return num3(s * 1e3) + QStringLiteral(" ms");
    return num3(s) + QStringLiteral(" s");
}

QString freqText(double hz) {
    if (hz >= 1e6) return num3(hz / 1e6) + QStringLiteral(" MHz");
    if (hz >= 1e3) return num3(hz / 1e3) + QStringLiteral(" kHz");
    return num3(hz) + QStringLiteral(" Hz");
}

ChannelSummary summarise(const LogicCapture& c, int ch) {
    ChannelSummary s;
    const int from = std::clamp(c.validFrom, 0, c.count());
    const int n = c.count() - from;
    if (n <= 0) {
        s.text = QStringLiteral("no data");
        return s;
    }
    const std::vector<int> edges = logicEdges(c, ch);
    qint64 high = 0;
    for (int i = from; i < c.count(); ++i) high += c.bit(i, ch);
    s.highFraction = double(high) / n;
    if (edges.empty()) {
        s.high = c.bit(from, ch);
        s.text = s.high ? QStringLiteral("steady high") : QStringLiteral("steady low");
        return s;
    }
    s.steady = false;
    std::map<int, int> hi, lo, period;
    int lastRise = -1, shortHi = 0, shortLo = 0;
    for (size_t k = 0; k < edges.size(); ++k) {
        const int i = edges[k];
        const bool rising = c.bit(i, ch);
        if (rising) {
            ++s.pulses;   // counted at its start; complete widths below
            if (lastRise >= 0) ++period[i - lastRise];
            lastRise = i;
        }
        if (k + 1 < edges.size()) {
            const int w = edges[k + 1] - i;
            if (rising) {
                ++hi[w];
                shortHi = shortHi ? std::min(shortHi, w) : w;
            } else {
                ++lo[w];
                shortLo = shortLo ? std::min(shortLo, w) : w;
            }
        }
    }
    if (c.bit(from, ch)) ++s.pulses;   // a pulse already high at the start
    s.shortestHighNs = c.ns(shortHi);
    s.shortestLowNs = c.ns(shortLo);
    std::vector<std::pair<int, int>> common(hi.begin(), hi.end());
    std::stable_sort(common.begin(), common.end(), [](const auto& a, const auto& b) { return a.second > b.second; });
    for (size_t k = 0; k < common.size() && k < 4; ++k) s.commonHigh.push_back({c.ns(common[k].first), common[k].second});
    if (!period.empty()) {
        const auto best = std::max_element(period.begin(), period.end(), [](const auto& a, const auto& b) { return a.second < b.second; });
        s.periodNs = c.ns(best->first);
    }
    QStringList parts;
    if (hi.empty()) {
        parts << (edges.size() == 1 ? QStringLiteral("one change, %1").arg(c.bit(edges[0], ch) ? QStringLiteral("low → high") : QStringLiteral("high → low"))
                                    : QStringLiteral("%1 changes").arg(edges.size()));
    } else {
        parts << (s.pulses == 1 ? QStringLiteral("1 pulse") : QStringLiteral("%1 pulses").arg(s.pulses));
        QStringList w;
        for (size_t k = 0; k < s.commonHigh.size() && k < 2; ++k)
            w << QStringLiteral("%1 ×%2").arg(timeText(s.commonHigh[k].first * 1e-9)).arg(s.commonHigh[k].second);
        parts << QStringLiteral("commonest %1").arg(w.join(QStringLiteral(", ")));
        parts << QStringLiteral("shortest high %1, low %2").arg(timeText(s.shortestHighNs * 1e-9), shortLo ? timeText(s.shortestLowNs * 1e-9) : QStringLiteral("–"));
        if (s.periodNs > 0)
            parts << QStringLiteral("every %1 (%2)").arg(timeText(s.periodNs * 1e-9), freqText(1e9 / s.periodNs));
    }
    parts << QStringLiteral("%1 % high").arg(s.highFraction * 100, 0, 'f', s.highFraction < 0.1 ? 1 : 0);
    s.text = parts.join(QStringLiteral(" · "));
    return s;
}

QString logicHeadline(const LogicCapture& c) {
    QString h = QStringLiteral("%1 at %2").arg(timeText(c.seconds()), freqText(c.rate));
    if (!c.triggerText.isEmpty()) h += QStringLiteral(", ") + c.triggerText;
    if (c.validFrom > 0) h += QStringLiteral(" (first %1 not filled)").arg(timeText(c.validFrom / c.rate));
    return h;
}

QString logicSummaryText(const LogicCapture& c) {
    QStringList lines{logicHeadline(c)};
    int w = 4;
    for (int ch = 0; ch < kLogicChannels; ++ch) w = std::max(w, int(c.name(ch).size()));
    for (int ch = 0; ch < kLogicChannels; ++ch)
        if ((c.enabled >> ch) & 1) lines << QStringLiteral("%1  %2").arg(c.name(ch), -w).arg(summarise(c, ch).text);
    return lines.join(QLatin1Char('\n'));
}

QJsonObject logicSummaryJson(const LogicCapture& c) {
    QJsonArray chans;
    for (int ch = 0; ch < kLogicChannels; ++ch) {
        if (!((c.enabled >> ch) & 1)) continue;
        const ChannelSummary s = summarise(c, ch);
        QJsonArray common;
        for (const auto& [w, n] : s.commonHigh) common.append(QJsonObject{{QStringLiteral("ns"), w}, {QStringLiteral("count"), n}});
        QJsonObject o{{QStringLiteral("channel"), ch + 1}, {QStringLiteral("name"), c.name(ch)}, {QStringLiteral("steady"), s.steady},
                      {QStringLiteral("high_fraction"), s.highFraction}, {QStringLiteral("pulses"), s.pulses},
                      {QStringLiteral("commonest_high"), common}, {QStringLiteral("text"), s.text}};
        if (s.steady) o.insert(QStringLiteral("level"), s.high ? QStringLiteral("high") : QStringLiteral("low"));
        if (s.shortestHighNs > 0) o.insert(QStringLiteral("shortest_high_ns"), s.shortestHighNs);
        if (s.shortestLowNs > 0) o.insert(QStringLiteral("shortest_low_ns"), s.shortestLowNs);
        if (s.periodNs > 0) o.insert(QStringLiteral("period_ns"), s.periodNs);
        chans.append(o);
    }
    QJsonObject o = c.meta();
    o.remove(QStringLiteral("format"));
    o.remove(QStringLiteral("version"));
    o.remove(QStringLiteral("channels"));
    o.insert(QStringLiteral("headline"), logicHeadline(c));
    o.insert(QStringLiteral("channels"), chans);
    return o;
}

// --- protocol ---------------------------------------------------------------------------------------------

QByteArray logicPacket(const QByteArray& body) {
    QByteArray out("\x55\xaa", 2);
    for (char ch : body) {
        const quint8 b = quint8(ch);
        if (b == 0xAA || b == 0x55 || b == 0xF0) {
            out.append(char(0xF0));
            out.append(char(b ^ 0xF0));
        } else {
            out.append(ch);
        }
    }
    out.append("\xaa\x55", 2);
    return out;
}

bool takeLogicPacket(QByteArray* buf, QByteArray* body) {
    const int start = buf->indexOf(QByteArray("\x55\xaa", 2));
    if (start < 0) {
        if (buf->size() > 1) buf->remove(0, buf->size() - 1);   // keep a possible first byte of the start
        return false;
    }
    // AA 55 cannot occur inside an escaped body
    const int end = buf->indexOf(QByteArray("\xaa\x55", 2), start + 2);
    if (end < 0) return false;
    body->clear();
    for (int i = start + 2; i < end; ++i) {
        const quint8 b = quint8(buf->at(i));
        if (b == 0xF0 && i + 1 < end) body->append(char(quint8(buf->at(++i)) ^ 0xF0));
        else body->append(char(b));
    }
    buf->remove(0, end + 2);
    return true;
}

QByteArray logicRequestBody(const LogicRequest& r) {
    QByteArray b(49, '\0');
    auto* p = reinterpret_cast<uchar*>(b.data());
    p[0] = 1;                                   // command: capture
    p[1] = uchar(r.type);
    p[2] = uchar(r.channel);
    p[3] = uchar(r.invertedOrCount);
    qToLittleEndian<quint16>(r.value, p + 5);   // p[4]: padding
    for (int c = 0; c < 24; ++c) p[7 + c] = c < r.channelCount ? uchar(c) : 0;
    p[31] = uchar(r.channelCount);              // p[32]: padding
    qToLittleEndian<quint32>(r.frequency, p + 33);
    qToLittleEndian<quint32>(r.pre, p + 37);
    qToLittleEndian<quint32>(r.post, p + 41);
    p[45] = 0;                                  // loop count
    p[46] = 0;                                  // measure bursts
    p[47] = 0;                                  // capture mode 0: 8 channels, one byte per sample
    return b;
}

bool parseLogicRequest(const QByteArray& body, LogicRequest* r) {
    if (body.size() < 49 || body[0] != 1) return false;
    const auto* p = reinterpret_cast<const uchar*>(body.constData());
    r->type = LogicTriggerType(p[1]);
    r->channel = p[2];
    r->invertedOrCount = p[3];
    r->value = qFromLittleEndian<quint16>(p + 5);
    r->channelCount = p[31];
    r->frequency = qFromLittleEndian<quint32>(p + 33);
    r->pre = qFromLittleEndian<quint32>(p + 37);
    r->post = qFromLittleEndian<quint32>(p + 41);
    return true;
}

bool LogicBoardInfo::parseLine(const QString& raw) {
    const QString l = raw.trimmed();
    auto val = [&](const char* key) { return l.mid(int(qstrlen(key))).toLongLong(); };
    if (l.startsWith(QLatin1String("LOGIC_ANALYZER"))) id = l;
    else if (l.startsWith(QLatin1String("FREQ:"))) frequency = val("FREQ:");
    else if (l.startsWith(QLatin1String("BLASTFREQ:"))) blastFrequency = val("BLASTFREQ:");
    else if (l.startsWith(QLatin1String("BUFFER:"))) buffer = val("BUFFER:");
    else if (l.startsWith(QLatin1String("CHANNELS:"))) channels = int(val("CHANNELS:"));
    else return false;
    return true;
}

std::vector<double> logicWindows() {
    return {10e-6, 20e-6, 50e-6, 100e-6, 200e-6, 500e-6, 1e-3, 2e-3, 3.9e-3, 10e-3, 20e-3, 50e-3, 100e-3};
}

double logicRateFor(double window, const LogicBoardInfo& info) {
    static const double rates[] = {100e6, 50e6, 25e6, 20e6, 10e6, 5e6, 2e6, 1e6, 500e3, 200e3, 100e3};
    for (double r : rates)
        if (r <= info.frequency && window * r <= double(info.maxSamples()) + 0.5) return r;
    return 100e3;
}

LogicRequest logicRequestFor(const LogicSettings& s, const LogicBoardInfo& info, bool immediate, int level) {
    LogicRequest r;
    const double rate = logicRateFor(s.window, info);
    const quint32 n = quint32(std::clamp<double>(std::round(s.window * rate), 100, double(info.maxSamples())));
    r.frequency = quint32(rate);
    if (immediate) {
        // a one-channel pattern on CH8 at the level it has: fires at once (the complex trigger reacts about
        // 10 samples late, so 10 more before it)
        r.type = LogicTriggerType::Complex;
        r.channel = kLogicChannels - 1;
        r.invertedOrCount = 1;
        r.value = quint16(level ? 1 : 0);
        r.pre = 20;
        r.post = n - 20;
    } else {
        r.type = LogicTriggerType::Edge;
        r.channel = std::clamp(s.channel, 0, kLogicChannels - 1);
        r.invertedOrCount = s.rising ? 0 : 1;
        r.pre = quint32(std::clamp<double>(std::round(n * s.pretrigger), 2, n - 2));
        r.post = n - r.pre;
    }
    return r;
}

QString logicTriggerText(const LogicSettings& s, const QStringList& names) {
    const QString n = s.channel < names.size() && !names[s.channel].trimmed().isEmpty() ? names[s.channel].trimmed() : QStringLiteral("CH%1").arg(s.channel + 1);
    return QStringLiteral("%1 edge on %2").arg(s.rising ? QStringLiteral("rising") : QStringLiteral("falling"), n);
}

// --- exports ----------------------------------------------------------------------------------------------

QByteArray logicCsv(const LogicCapture& c) {
    QByteArray out("time_us");
    std::vector<int> chans;
    for (int ch = 0; ch < kLogicChannels; ++ch)
        if ((c.enabled >> ch) & 1) {
            chans.push_back(ch);
            QString n = c.name(ch);
            n.replace(QLatin1Char('"'), QStringLiteral("\"\""));
            out += ",\"" + n.toUtf8() + '"';
        }
    out += '\n';
    quint8 mask = 0;
    for (int ch : chans) mask |= quint8(1u << ch);
    const auto* d = reinterpret_cast<const quint8*>(c.samples.constData());
    const int from = std::clamp(c.validFrom, 0, c.count());
    auto row = [&](int i) {
        out += QByteArray::number((i - c.trigger) * 1e6 / c.rate, 'f', 3);
        for (int ch : chans) out += (d[i] >> ch) & 1 ? ",1" : ",0";
        out += '\n';
    };
    for (int i = from; i < c.count(); ++i)
        if (i == from || i == c.count() - 1 || ((d[i] ^ d[i - 1]) & mask)) row(i);
    return out;
}

QByteArray logicVcd(const LogicCapture& c) {
    const qint64 step = std::max<qint64>(1, std::llround(1e9 / c.rate));   // ns per sample
    QByteArray o;
    o += "$date " + isoLocal(c.t).toUtf8() + " $end\n";
    o += "$version " + recorderName().toUtf8() + " $end\n";
    o += "$comment " + logicHeadline(c).toUtf8() + "; trigger at " + QByteArray::number((c.trigger - c.validFrom) * step) + " ns $end\n";
    o += "$timescale 1 ns $end\n$scope module logic $end\n";
    std::vector<int> chans;
    for (int ch = 0; ch < kLogicChannels; ++ch)
        if ((c.enabled >> ch) & 1) {
            chans.push_back(ch);
            QString n = c.name(ch);
            n.replace(QRegularExpression(QStringLiteral("\\s+")), QStringLiteral("_"));
            o += "$var wire 1 " + QByteArray(1, char('a' + ch)) + ' ' + n.toUtf8() + " $end\n";
        }
    o += "$upscope $end\n$enddefinitions $end\n";
    const auto* d = reinterpret_cast<const quint8*>(c.samples.constData());
    const int from = std::clamp(c.validFrom, 0, c.count());
    if (from >= c.count()) return o;
    o += "#0\n$dumpvars\n";
    for (int ch : chans) o += QByteArray((d[from] >> ch) & 1 ? "1" : "0") + char('a' + ch) + '\n';
    o += "$end\n";
    for (int i = from + 1; i < c.count(); ++i) {
        const quint8 x = d[i] ^ d[i - 1];
        if (!x) continue;
        bool stamped = false;
        for (int ch : chans)
            if ((x >> ch) & 1) {
                if (!stamped) o += '#' + QByteArray::number((i - from) * step) + '\n', stamped = true;
                o += QByteArray((d[i] >> ch) & 1 ? "1" : "0") + char('a' + ch) + '\n';
            }
    }
    o += '#' + QByteArray::number((c.count() - from) * step) + '\n';
    return o;
}

// --- storage ----------------------------------------------------------------------------------------------

bool writeLogicCapture(SessionWriter* w, const LogicCapture& c, QJsonObject* event, QString* error) {
    QJsonArray sources = w->sources();
    bool has = false;
    for (const QJsonValue& v : sources) has = has || v.toObject().value(QStringLiteral("id")).toString() == QLatin1String("logic");
    if (!has) {
        QJsonObject src{{QStringLiteral("id"), QStringLiteral("logic")},
                        {QStringLiteral("kind"), QStringLiteral("logic")},
                        {QStringLiteral("label"), c.simulated ? QStringLiteral("Simulated logic analyser board") : QStringLiteral("Logic analyser board")},
                        {QStringLiteral("board"), c.board},
                        {QStringLiteral("port"), c.port}};
        if (c.simulated) src.insert(QStringLiteral("demo"), true);
        sources.append(src);
        w->setSources(sources);
    }
    int k = 1;
    QString base;
    do base = QStringLiteral("raw/logic_%1").arg(k++, 3, 10, QLatin1Char('0'));
    while (QFileInfo::exists(w->path(base + QStringLiteral(".bin"))));
    QSaveFile bin(w->path(base + QStringLiteral(".bin")));
    QSaveFile js(w->path(base + QStringLiteral(".json")));
    if (!bin.open(QIODevice::WriteOnly) || bin.write(c.samples) != c.samples.size() || !bin.commit() || !js.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("cannot write %1").arg(w->path(base + QStringLiteral(".bin")));
        return false;
    }
    QJsonObject meta = c.meta();
    meta.insert(QStringLiteral("summary"), logicSummaryText(c));
    js.write(QJsonDocument(meta).toJson(QJsonDocument::Indented));
    if (!js.commit()) {
        if (error) *error = QStringLiteral("cannot write %1").arg(w->path(base + QStringLiteral(".json")));
        return false;
    }
    const QJsonObject ev = w->event(c.t > 0 ? c.t : wallNow(), QStringLiteral("logic"),
                                    {{QStringLiteral("src"), QStringLiteral("logic")},
                                     {QStringLiteral("file"), base + QStringLiteral(".bin")},
                                     {QStringLiteral("meta"), base + QStringLiteral(".json")},
                                     {QStringLiteral("samples"), c.count()},
                                     {QStringLiteral("rate_hz"), c.rate},
                                     {QStringLiteral("text"), logicHeadline(c)}});
    if (event) *event = ev;
    return true;
}

bool saveLogicRecording(const LogicCapture& c, const QString& name, QString* projectFolder, QString* error, const QString& workspace) {
    const double now = c.t > 0 ? c.t : wallNow();
    QString base = stampName(now);
    const QString clean = QString(name).trimmed().replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9._-]+")), QStringLiteral("_"));
    base += QLatin1Char('-') + (clean.isEmpty() ? QStringLiteral("logic") : clean);
    const QString ws = workspace.isEmpty() ? workspaceDir() : workspace;
    QString folder = QDir(ws).filePath(base);
    for (int k = 2; QFileInfo::exists(folder); ++k) folder = QDir(ws).filePath(base + QStringLiteral("-%1").arg(k));
    Project project;
    if (!Project::create(folder, &project, error)) return false;
    SessionWriter w;
    QJsonObject meta{{QStringLiteral("note"), name.trimmed()}};
    if (c.simulated) meta.insert(QStringLiteral("demo"), true);
    if (!w.create(QDir(folder).filePath(stampName(now) + QStringLiteral("-libretap")), meta, error)) return false;
    if (!writeLogicCapture(&w, c, nullptr, error)) return false;
    w.finish();
    if (!project.addSession(w.folder(), error)) return false;
    if (!project.sessions.empty()) project.sessions[0].t0 = project.sessions[0].session.start();
    if (!project.save(error)) return false;
    if (projectFolder) *projectFolder = folder;
    return true;
}

bool loadLogicCapture(const QString& sessionFolder, const QJsonObject& event, LogicCapture* out, QString* error) {
    const QDir d(sessionFolder);
    QFile js(d.filePath(event.value(QStringLiteral("meta")).toString()));
    QFile bin(d.filePath(event.value(QStringLiteral("file")).toString()));
    if (!js.open(QIODevice::ReadOnly) || !bin.open(QIODevice::ReadOnly)) {
        if (error) *error = QStringLiteral("the capture's files are missing in %1").arg(sessionFolder);
        return false;
    }
    if (!LogicCapture::fromMeta(QJsonDocument::fromJson(js.readAll()).object(), out)) {
        if (error) *error = QStringLiteral("%1 is not a logic capture").arg(js.fileName());
        return false;
    }
    out->samples = bin.readAll();
    out->validFrom = std::clamp(out->validFrom, 0, out->count());
    return true;
}

}  // namespace lt
