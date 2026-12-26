#pragma once
// A session: one recording by one recorder (LibreTap here, or Tick on the instrument's PC), as a plain folder
// (../docs/FORMAT.md): session.json, events.jsonl (append, flushed line by line), frames/, files/, raw/.
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QMutex>
#include <QString>
#include <QStringList>

#include <set>
#include <vector>

namespace lt {

// Writes a session as it is recorded. event() may be called from any thread.
class SessionWriter {
public:
    ~SessionWriter();
    // Creates the folder (and frames/, raw/) and writes session.json with these fields added to the standard ones.
    bool create(const QString& folder, const QJsonObject& meta, QString* error);
    void setSources(const QJsonArray& sources);   // rewrites session.json
    QJsonArray sources() const { return meta_.value(QStringLiteral("sources")).toArray(); }
    // Appends one event line and flushes it. Returns the line written (without the newline) as an object.
    QJsonObject event(double t, const QString& kind, const QJsonObject& fields = {});
    // Ends the session: session.json gets "ended" and these fields.
    void finish(const QJsonObject& extra = {});
    QString folder() const { return folder_; }
    QString path(const QString& relative) const;
    double started() const { return started_; }

private:
    void writeMeta();
    QString folder_;
    QJsonObject meta_;
    QFile events_;
    QMutex mutex_;
    double started_ = 0;
};

struct Event {
    double t = 0;
    QString kind, src;
    QJsonObject o;                 // the whole line
    QByteArray bytes() const;      // "hex" decoded
    QString str(const char* key) const { return o.value(QLatin1String(key)).toString(); }
};

// Which line of a serial tap is the PC's: a as wired, unless the source says otherwise: its "pc" field ("a" or "b",
// written by relabel) or, without one, names that say it (a "Instrument", b "PC"). Only a serial tap's lines can be
// reversed; the other sources know the direction, and for them this is false.
bool pcIsLineB(const QJsonObject& source);
// Whether the source says it outright ("pc", either value): then no analysis turns it.
bool pcIsSaid(const QJsonObject& source);
// What two names say: 0 = a is the PC, 1 = b is the PC, -1 = nothing. Only whole role names count, one on each line:
// "PC" or "Computer" against "Instrument" (any case), not "To PC" or "From instrument".
int pcByNames(const QString& a, const QString& b);

struct Session {
    QString folder;
    QJsonObject meta;              // session.json
    std::vector<Event> events;     // sorted by t (stable: equal times keep file order)
    std::set<QString> turned;      // sources whose lines the analysis found reversed (resolveSides)
    int badLines = 0;              // lines that were not JSON (not counting a cut-off last line)
    bool cutOff = false;           // the last line was incomplete (recorder stopped mid-write) and was ignored
    QStringList notes;             // what else is missing or cut off (a Tick session's USB recording), one sentence each

    static bool isSession(const QString& folder);
    static bool load(const QString& folder, Session* out, QString* error);

    QString name() const;          // folder name
    QString recorder() const { return meta.value(QStringLiteral("recorder")).toString(); }
    QJsonArray sources() const { return meta.value(QStringLiteral("sources")).toArray(); }
    QJsonObject source(const QString& id) const;
    bool hasSourceKind(const QString& kind) const;
    QString sourceKind(const QString& id) const { return source(id).value(QStringLiteral("kind")).toString(); }
    // Direction of a data event, the same for every analysis: 0 = PC → instrument, 1 = instrument → PC, -1 = not known
    int role(const Event& e) const;
    double start() const;          // first event (or session.json's "t_started")
    double end() const;            // last event
    int count(const QString& kind) const;
};

}  // namespace lt
