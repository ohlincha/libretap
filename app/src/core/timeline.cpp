#include "timeline.h"

#include <QDir>
#include <QPainter>

#include <algorithm>

#include "util.h"

namespace lt {

void Timeline::build(const Project& p) {
    rows.clear();
    marks.clear();
    syncs.clear();
    pictures.clear();
    for (int s = 0; s < int(p.sessions.size()); ++s) {
        const ProjectSession& ps = p.sessions[s];
        const Session& ss = ps.session;
        for (int e = 0; e < int(ss.events.size()); ++e) {
            const Event& ev = ss.events[e];
            const TItem it{ps.toProject(ev.t), s, e};
            if (ev.kind == QLatin1String("frame")) {
                auto pic = std::find_if(pictures.begin(), pictures.end(), [&](const Picture& x) { return x.s == s && x.src == ev.src; });
                if (pic == pictures.end()) {
                    Picture np;
                    np.s = s;
                    np.src = ev.src;
                    np.kind = ss.sourceKind(ev.src);
                    const QString label = ss.source(ev.src).value(QStringLiteral("label")).toString();
                    np.label = np.kind == QLatin1String("screen") ? QStringLiteral("Screen (Tick on %1)").arg(ss.meta.value(QStringLiteral("host")).toString(QStringLiteral("the instrument PC")))
                                                                  : QStringLiteral("Camera") + (label.isEmpty() ? QString() : QStringLiteral(": ") + label);
                    pictures.push_back(np);
                    pic = pictures.end() - 1;
                }
                pic->frames.push_back(it);
                continue;
            }
            if (ev.kind == QLatin1String("mark")) marks.push_back(it);
            if (ev.kind == QLatin1String("sync")) syncs.push_back(it);
            rows.push_back(it);
        }
    }
    auto byT = [](const TItem& a, const TItem& b) { return a.t < b.t; };
    std::stable_sort(rows.begin(), rows.end(), byT);
    std::stable_sort(marks.begin(), marks.end(), byT);
    std::stable_sort(syncs.begin(), syncs.end(), byT);
    for (Picture& pic : pictures) std::stable_sort(pic.frames.begin(), pic.frames.end(), byT);
    // a camera first: it is what the operator saw; Tick screens are sharper, so they come first when present
    std::stable_sort(pictures.begin(), pictures.end(), [](const Picture& a, const Picture& b) {
        return (a.kind == QLatin1String("screen")) > (b.kind == QLatin1String("screen"));
    });
    start = p.start();
    end = p.end();
}

int Timeline::rowAt(double t) const {
    auto it = std::upper_bound(rows.begin(), rows.end(), t, [](double v, const TItem& r) { return v < r.t; });
    return int(it - rows.begin()) - 1;
}

RowText describe(const Project& p, const TItem& i) {
    const Session& s = p.sessions[i.s].session;
    const Event& e = s.events[i.e];
    RowText r;
    if (e.kind == QLatin1String("data")) {
        const QByteArray b = e.bytes();
        r.text = textView(b);
        r.hex = hexView(b);
        const QString dir = e.str("dir");
        const QJsonObject src = s.source(e.src);
        if (dir == QLatin1String("a") || dir == QLatin1String("b")) {
            const QJsonObject names = src.value(QStringLiteral("names")).toObject();
            QString a = names.value(QStringLiteral("a")).toString(QStringLiteral("PC"));
            QString bn = names.value(QStringLiteral("b")).toString(QStringLiteral("Instrument"));
            if (s.turned.count(e.src) && pcByNames(a, bn) >= 0) a.swap(bn);   // found reversed: role names follow
            r.dir = s.role(e);
            r.who = dir == QLatin1String("a") ? a + QStringLiteral(" → ") + bn : bn + QStringLiteral(" → ") + a;
            if (src.value(QStringLiteral("kind")).toString() == QLatin1String("ethernet")) {   // which conversation
                const QString conn = e.str("conn"), port = conn.section(QLatin1Char(':'), -1);
                r.who += QStringLiteral(" (%1 %2)").arg(e.str("proto").toUpper(), port);
            }
        } else if (src.value(QStringLiteral("kind")).toString() == QLatin1String("usb-pico") ||
                   src.value(QStringLiteral("kind")).toString() == QLatin1String("usbpcap")) {
            r.dir = dir == QLatin1String("out") ? 0 : 1;
            const QString device = src.value(QStringLiteral("name")).toString(QStringLiteral("Instrument"));   // Tick: the device's name
            r.who = (r.dir == 0 ? QStringLiteral("PC → ") + device : device + QStringLiteral(" → PC")) +
                    QStringLiteral(" (USB ep %1)").arg(e.o.value(QStringLiteral("ep")).toInt());
        } else {
            QString label = src.value(QStringLiteral("port")).toString();     // Tick 0.9.3: "COM1", "unknown (handle 0x1C4)"
            if (label.isEmpty()) {
                label = src.value(QStringLiteral("label")).toString(e.src);
                if (const int k = label.indexOf(QStringLiteral(" (")); k > 0) label = label.left(k);   // "COM1 (VENDOR.EXE)" → COM1
            }
            r.dir = dir == QLatin1String("out") ? 0 : dir == QLatin1String("in") ? 1 : -1;
            r.who = (r.dir == 0 ? QStringLiteral("Program wrote") : r.dir == 1 ? QStringLiteral("Program read") : dir) +
                    QStringLiteral(" (%1)").arg(label);
        }
    } else if (e.kind == QLatin1String("mark")) {
        r.who = QStringLiteral("Mark %1").arg(e.o.value(QStringLiteral("n")).toInt());
        r.text = e.str("note");
    } else if (e.kind == QLatin1String("sync")) {
        r.who = QStringLiteral("Sync %1").arg(e.o.value(QStringLiteral("n")).toInt());
        r.text = QStringLiteral("(%1)").arg(s.recorder());
    } else if (e.kind == QLatin1String("config")) {
        r.who = QStringLiteral("Port settings");
        QStringList parts;
        for (auto it = e.o.begin(); it != e.o.end(); ++it)
            if (it.key() != QLatin1String("t") && it.key() != QLatin1String("kind") && it.key() != QLatin1String("src"))
                parts << it.key() + QLatin1Char('=') + (it->isString() ? it->toString() : it->isObject() ? QStringLiteral("{…}") : QString::number(it->toDouble()));
        r.text = e.src + QStringLiteral(": ") + parts.join(QLatin1Char(' '));
    } else if (e.kind == QLatin1String("input")) {
        r.who = QStringLiteral("Operator");
        const QString what = e.str("what");
        r.text = what == QLatin1String("window") ? QStringLiteral("window: %1").arg(e.str("title"))
                 : what == QLatin1String("click") ? QStringLiteral("%1 click at %2,%3 in \"%4\"").arg(e.str("button")).arg(e.o.value(QStringLiteral("x")).toInt()).arg(e.o.value(QStringLiteral("y")).toInt()).arg(e.str("window"))
                 : what == QLatin1String("key") ? QStringLiteral("key %1").arg(e.str("key"))
                                                 : what;
    } else if (e.kind == QLatin1String("open") || e.kind == QLatin1String("close")) {
        r.who = e.kind == QLatin1String("open") ? QStringLiteral("Port opened") : QStringLiteral("Port closed");
        r.text = e.src + (e.o.contains(QStringLiteral("path")) ? QStringLiteral(" ") + e.str("path") : QString());
    } else if (e.kind == QLatin1String("call")) {
        r.who = e.str("call");
        r.text = e.src + QStringLiteral(" ") + e.str("code");
        r.hex = e.str("in");
    } else if (e.kind == QLatin1String("usb")) {
        const QString device = s.source(e.src).value(QStringLiteral("name")).toString();
        r.who = device.isEmpty() ? QStringLiteral("USB") : QStringLiteral("USB control (%1)").arg(device);
        r.text = e.str("what");
        r.hex = hexView(e.bytes());
    } else if (e.kind == QLatin1String("logic")) {
        r.who = QStringLiteral("Logic analyser");
        r.text = e.str("text");
    } else if (e.kind == QLatin1String("packet")) {
        r.who = QStringLiteral("Network");
        r.text = e.str("text");
    } else if (e.kind == QLatin1String("error")) {
        r.who = QStringLiteral("Problem");
        r.text = e.str("text");
    } else {
        r.who = e.kind == QLatin1String("status") ? QStringLiteral("Note") : e.kind;
        r.text = e.str("text");
    }
    return r;
}

QImage ScreenBuilder::at(const Project& p, const Picture& pic, double t, double* frameTime) {
    const auto& fr = pic.frames;
    const int last = int(std::upper_bound(fr.begin(), fr.end(), t, [](double v, const TItem& r) { return v < r.t; }) - fr.begin()) - 1;
    if (frameTime) *frameTime = last >= 0 ? fr[last].t : -1e300;
    if (last < 0) return {};
    const Session& s = p.sessions[pic.s].session;
    auto load = [&](int k) { return QImage(QDir(s.folder).filePath(s.events[fr[k].e].str("file"))); };
    auto isFull = [&](int k) { return s.events[fr[k].e].o.value(QStringLiteral("full")).toBool(true); };
    if (pic.kind != QLatin1String("screen")) return load(last);   // camera stills are whole pictures
    int from = last;
    while (from > 0 && !isFull(from)) --from;                     // the last full frame
    int k = from;
    if (cachePic_ == &pic && cacheIndex_ >= from && cacheIndex_ <= last && !image_.isNull()) {
        k = cacheIndex_ + 1;                                       // continue from the cache
    } else {
        image_ = load(from).convertToFormat(QImage::Format_RGB32);
        k = from + 1;
    }
    QPainter painter;
    for (; k <= last; ++k) {
        const QJsonObject& o = s.events[fr[k].e].o;
        const QImage part = load(k);
        if (isFull(k)) {
            image_ = part.convertToFormat(QImage::Format_RGB32);
            continue;
        }
        if (image_.isNull()) continue;
        if (!painter.isActive()) painter.begin(&image_);
        painter.drawImage(QPoint(o.value(QStringLiteral("x")).toInt(), o.value(QStringLiteral("y")).toInt()), part);
    }
    if (painter.isActive()) painter.end();
    cachePic_ = &pic;
    cacheIndex_ = last;
    return image_;
}

std::vector<QRect> changedRegions(const QImage& a0, const QImage& b0) {
    if (a0.isNull() || b0.isNull()) return {};
    if (a0.size() != b0.size()) return {QRect(QPoint(0, 0), b0.size())};
    const QImage a = a0.convertToFormat(QImage::Format_RGB32), b = b0.convertToFormat(QImage::Format_RGB32);
    const int cell = 16, W = (a.width() + cell - 1) / cell, H = (a.height() + cell - 1) / cell;
    std::vector<char> hit(size_t(W) * H, 0);
    for (int y = 0; y < a.height(); ++y) {
        const QRgb* pa = reinterpret_cast<const QRgb*>(a.constScanLine(y));
        const QRgb* pb = reinterpret_cast<const QRgb*>(b.constScanLine(y));
        for (int x = 0; x < a.width(); ++x) {
            const QRgb u = pa[x], v = pb[x];
            if (u == v) continue;
            const int d = std::max({std::abs(qRed(u) - qRed(v)), std::abs(qGreen(u) - qGreen(v)), std::abs(qBlue(u) - qBlue(v))});
            if (d > 48) ++hit[size_t(y / cell) * W + x / cell];   // counts saturate harmlessly below
            if (hit[size_t(y / cell) * W + x / cell] > 100) hit[size_t(y / cell) * W + x / cell] = 100;
        }
    }
    // cells with a few strongly changed pixels; neighbouring cells joined into one rectangle
    std::vector<char> on(hit.size());
    for (size_t i = 0; i < hit.size(); ++i) on[i] = hit[i] >= 4;
    std::vector<QRect> out;
    std::vector<int> stack;
    for (int i = 0; i < W * H; ++i) {
        if (!on[size_t(i)]) continue;
        int x0 = W, y0 = H, x1 = -1, y1 = -1;
        stack.push_back(i);
        on[size_t(i)] = 0;
        while (!stack.empty()) {
            const int k = stack.back();
            stack.pop_back();
            const int cx = k % W, cy = k / W;
            x0 = std::min(x0, cx), y0 = std::min(y0, cy), x1 = std::max(x1, cx), y1 = std::max(y1, cy);
            for (int dy = -1; dy <= 1; ++dy)
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = cx + dx, ny = cy + dy;
                    if (nx < 0 || ny < 0 || nx >= W || ny >= H || !on[size_t(ny * W + nx)]) continue;
                    on[size_t(ny * W + nx)] = 0;
                    stack.push_back(ny * W + nx);
                }
        }
        out.push_back(QRect(x0 * cell, y0 * cell, (x1 - x0 + 1) * cell, (y1 - y0 + 1) * cell).intersected(a.rect()));
    }
    return out;
}

BeforeAfter beforeAfter(const Project& p, const Picture& pic, double t, double window) {
    BeforeAfter r;
    ScreenBuilder sb;
    r.before = sb.at(p, pic, t, &r.beforeT);
    for (const TItem& f : pic.frames) {
        if (f.t <= t) continue;
        if (f.t - t > window) break;
        double ft = 0;
        const QImage img = sb.at(p, pic, f.t, &ft);   // steps forward from the cache
        if (img.isNull()) continue;
        if (r.before.isNull()) {                        // nothing before: the first picture is the "after"
            r.after = img.copy();
            r.afterT = ft;
            break;
        }
        std::vector<QRect> ch = changedRegions(r.before, img);
        if (ch.empty()) continue;                       // a picture that changed nothing visible (noise)
        r.after = img.copy();
        r.afterT = ft;
        r.changed = std::move(ch);
        break;
    }
    if (!r.before.isNull()) r.before = r.before.copy();   // detach from the builder
    return r;
}

}  // namespace lt
