#include "logicview.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QFileDialog>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSettings>
#include <QSignalBlocker>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>
#include <climits>
#include <cmath>
#include <set>

#include "core/recorder.h"
#include "core/util.h"
#include "theme.h"

namespace lt::gui {

namespace {
QSettings appSettings() { return QSettings(QStringLiteral("LibreTap"), QStringLiteral("LibreTap")); }

constexpr int kNameWidth = 120;   // the names' column
constexpr int kAxisHeight = 24;

QFrame* card(const QString& title, QBoxLayout** body) {
    auto* f = new QFrame;
    f->setObjectName(QStringLiteral("card"));
    auto* v = new QVBoxLayout(f);
    v->setContentsMargins(14, 10, 14, 12);
    v->setSpacing(8);
    if (!title.isEmpty()) {
        auto* t = new QLabel(title);
        t->setObjectName(QStringLiteral("cardTitle"));
        v->addWidget(t);
    }
    *body = v;
    return f;
}

void setDot(QLabel* l, const char* state) {
    l->setProperty("state", QString::fromLatin1(state));
    l->style()->unpolish(l);
    l->style()->polish(l);
}

double niceStep(double raw) {
    const double p = std::pow(10.0, std::floor(std::log10(raw)));
    for (double m : {1.0, 2.0, 5.0, 10.0})
        if (m * p >= raw) return m * p;
    return 10 * p;
}
}  // namespace

// --- the traces -----------------------------------------------------------------------------------------

WaveView::WaveView(QWidget* parent) : QWidget(parent) {
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::ClickFocus);
    cap_.names.clear();
    for (int c = 0; c < kLogicChannels; ++c) cap_.names << QStringLiteral("CH%1").arg(c + 1);
}

void WaveView::setCapture(const LogicCapture& c) {
    const bool sameLength = !cap_.empty() && c.count() == cap_.count() && c.rate == cap_.rate;
    const QStringList names = cap_.names;
    cap_ = c;
    if (c.names.isEmpty()) cap_.names = names;
    edges_.assign(kLogicChannels, {});
    summaries_.assign(kLogicChannels, {});
    for (int ch = 0; ch < kLogicChannels; ++ch) {
        edges_[size_t(ch)] = logicEdges(cap_, ch);
        summaries_[size_t(ch)] = summarise(cap_, ch).text;
    }
    if (!sameLength) {
        cursor_ = -1;
        fit();
    }
    clampView();
    update();
}

void WaveView::setNames(const QStringList& names) {
    cap_.names = names;
    update();
}

void WaveView::setShown(quint8 mask) {
    cap_.enabled = mask;
    update();
}

void WaveView::fit() {
    v0_ = 0;
    v1_ = std::max(1, cap_.count());
    update();
}

void WaveView::clampView() {
    const double n = std::max(1, cap_.count());
    double w = std::clamp(v1_ - v0_, std::min(20.0, n), n);
    v0_ = std::clamp(v0_, 0.0, n - w);
    v1_ = v0_ + w;
}

void WaveView::zoom(double f, double atX) {
    const double at = atX < 0 ? (v0_ + v1_) / 2 : sampleAt(atX);
    const double w = (v1_ - v0_) / f;
    const double frac = (at - v0_) / std::max(1e-9, v1_ - v0_);
    v0_ = at - frac * w;
    v1_ = v0_ + w;
    clampView();
    update();
}

std::vector<int> WaveView::lanes() const {
    std::vector<int> l;
    for (int c = 0; c < kLogicChannels; ++c)
        if ((cap_.enabled >> c) & 1) l.push_back(c);
    return l;
}

QRectF WaveView::plotRect() const { return QRectF(kNameWidth, 6, width() - kNameWidth - 10, height() - 6 - kAxisHeight); }

double WaveView::xOf(double s) const {
    const QRectF r = plotRect();
    return r.left() + (s - v0_) / std::max(1e-9, v1_ - v0_) * r.width();
}

double WaveView::sampleAt(double x) const {
    const QRectF r = plotRect();
    return v0_ + (x - r.left()) / std::max(1.0, r.width()) * (v1_ - v0_);
}

void WaveView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, false);
    const QRectF all = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    p.setPen(QPen(theme::border(), 1));
    p.setBrush(theme::card());
    p.setRenderHint(QPainter::Antialiasing, true);
    p.drawRoundedRect(all, 12, 12);
    p.setRenderHint(QPainter::Antialiasing, false);
    const QColor text = palette().color(QPalette::WindowText);
    if (cap_.empty()) {
        p.setPen(theme::dim());
        p.drawText(rect(), Qt::AlignCenter, placeholder_);
        return;
    }
    const QRectF r = plotRect();
    const std::vector<int> ls = lanes();
    if (ls.empty()) {
        p.setPen(theme::dim());
        p.drawText(rect(), Qt::AlignCenter, QStringLiteral("No channels shown."));
        return;
    }
    const double laneH = r.height() / double(ls.size());
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.88);
    const QFontMetrics fmSmall(small);
    const bool withText = laneH >= 30 + fmSmall.height();
    const double traceH = std::clamp(laneH - (withText ? fmSmall.height() + 12 : 10), 8.0, 30.0);

    // time grid, relative to the trigger
    const double t0 = (v0_ - cap_.trigger) / cap_.rate, t1 = (v1_ - cap_.trigger) / cap_.rate;
    const double step = niceStep((t1 - t0) / std::max(2.0, r.width() / 110));
    QColor grid = theme::border();
    p.setFont(small);
    for (double t = std::ceil(t0 / step) * step; t <= t1 + step * 1e-6; t += step) {
        const double x = xOf(cap_.trigger + t * cap_.rate);
        p.setPen(QPen(grid, 1));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
        p.setPen(theme::dim());
        const QString label = std::fabs(t) < step * 1e-6 ? QStringLiteral("0") : (t > 0 ? QStringLiteral("+") : QString()) + timeText(t);
        p.drawText(QRectF(x - 60, r.bottom() + 3, 120, kAxisHeight - 4), Qt::AlignHCenter | Qt::AlignTop, label);
    }
    // the part the board did not fill
    if (cap_.validFrom > 0 && cap_.validFrom > v0_) {
        const double x0 = std::max(r.left(), xOf(0)), x1 = std::min(r.right(), xOf(cap_.validFrom));
        if (x1 > x0) {
            QColor h = theme::dim();
            h.setAlpha(60);
            p.fillRect(QRectF(x0, r.top(), x1 - x0, r.height()), QBrush(h, Qt::BDiagPattern));
            if (x1 - x0 > 60) {
                p.setPen(theme::dim());
                p.drawText(QRectF(x0, r.top(), x1 - x0, 18), Qt::AlignCenter, QStringLiteral("no data"));
            }
        }
    }
    // the trigger
    if (cap_.triggered && cap_.trigger >= v0_ && cap_.trigger <= v1_) {
        const double x = xOf(cap_.trigger);
        QPen pen(theme::markColor(), 1.5, Qt::DashLine);
        p.setPen(pen);
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    }
    if (cursor_ >= 0 && cursor_ >= v0_ && cursor_ <= v1_) {
        const double x = xOf(cursor_);
        p.setPen(QPen(theme::syncColor(), 1.5, Qt::DotLine));
        p.drawLine(QPointF(x, r.top()), QPointF(x, r.bottom()));
    }

    const QColor trace = theme::accent();
    const int a = std::max(0, int(std::floor(v0_))), b = std::min(cap_.count() - 1, int(std::ceil(v1_)));
    for (size_t li = 0; li < ls.size(); ++li) {
        const int ch = ls[li];
        const double top = r.top() + li * laneH;
        const double yHi = top + 6, yLo = yHi + traceH;
        // name
        QFont bold = font();
        bold.setBold(true);
        p.setFont(bold);
        p.setPen(text);
        p.drawText(QRectF(12, yHi - 4, kNameWidth - 18, traceH + 8), Qt::AlignVCenter | Qt::AlignLeft,
                   QFontMetrics(bold).elidedText(cap_.name(ch), Qt::ElideRight, kNameWidth - 18));
        if (li > 0) {
            p.setPen(QPen(theme::border(), 1));
            p.drawLine(QPointF(8, top), QPointF(r.right(), top));
        }
        // the trace: a level line, dense stretches as filled columns
        const std::vector<int>& e = edges_[size_t(ch)];
        const int from = std::max(a, cap_.validFrom);
        if (from <= b) {
            p.setPen(QPen(trace, 1.6));
            QPolygonF line;
            bool level = cap_.bit(from, ch);
            auto y = [&](bool l) { return l ? yHi : yLo; };
            line << QPointF(xOf(from), y(level));
            std::set<int> dense;
            int lastCol = INT_MIN;
            double lastX = xOf(from);
            bool drawn = level;   // the level the line is at
            for (auto it = std::upper_bound(e.begin(), e.end(), from); it != e.end() && *it <= b; ++it) {
                const double x = xOf(*it);
                const int col = int(std::floor(x));
                level = !level;
                if (col == lastCol) {   // several edges in one pixel: a filled column, drawn below
                    dense.insert(col);
                    continue;
                }
                if (drawn != !level) line << QPointF(lastX, y(!level));   // the level after a dense column
                line << QPointF(x, y(!level)) << QPointF(x, y(level));
                drawn = level;
                lastX = x;
                lastCol = col;
            }
            if (drawn != level) line << QPointF(lastX, y(level));
            line << QPointF(xOf(b + 1), y(level));
            p.drawPolyline(line);
            for (int col : dense) p.drawLine(QPointF(col + 0.5, yHi), QPointF(col + 0.5, yLo));
        }
        if (withText) {
            p.setFont(small);
            p.setPen(theme::dim());
            const QString t = fmSmall.elidedText(summaries_[size_t(ch)], Qt::ElideRight, int(r.width()) - 8);
            const QRectF tr(r.left(), yLo + 3, fmSmall.horizontalAdvance(t) + 8, fmSmall.height() + 2);
            p.fillRect(tr, theme::card());   // over the grid and the trigger line
            p.drawText(tr.adjusted(2, 0, 0, 0), Qt::AlignLeft | Qt::AlignTop, t);
        }
    }
}

QString WaveView::readoutAt(const QPoint& pt) const {
    if (cap_.empty()) return {};
    const QRectF r = plotRect();
    const std::vector<int> ls = lanes();
    if (ls.empty() || !r.contains(pt)) return {};
    const int li = std::clamp(int((pt.y() - r.top()) / (r.height() / ls.size())), 0, int(ls.size()) - 1);
    const int ch = ls[size_t(li)];
    const int i = std::clamp(int(std::floor(sampleAt(pt.x()))), 0, cap_.count() - 1);
    const double rel = (i - cap_.trigger) / cap_.rate;
    QStringList parts{cap_.name(ch), (rel > 0 ? QStringLiteral("+") : QString()) + (std::fabs(rel) < 0.5 / cap_.rate ? QStringLiteral("0") : timeText(rel))};
    if (i < cap_.validFrom) {
        parts << QStringLiteral("no data");
        return parts.join(QStringLiteral(" · "));
    }
    const std::vector<int>& e = edges_[size_t(ch)];
    const auto next = std::upper_bound(e.begin(), e.end(), i);
    const bool hasPrev = next != e.begin();
    const int start = hasPrev ? *(next - 1) : cap_.validFrom;
    const int end = next != e.end() ? *next : cap_.count();
    const bool high = cap_.bit(i, ch);
    const QString lv = high ? QStringLiteral("high") : QStringLiteral("low");
    if (hasPrev && next != e.end()) parts << QStringLiteral("%1 for %2").arg(lv, timeText((end - start) / cap_.rate));
    else if (e.empty()) parts << QStringLiteral("steady %1").arg(lv);
    else parts << QStringLiteral("%1 for at least %2").arg(lv, timeText((end - start) / cap_.rate));
    // period: from the rising edge at or before this point to the next one
    int rise = -1;
    for (auto it = next; it != e.begin();) {
        --it;
        if (cap_.bit(*it, ch)) {
            rise = *it;
            break;
        }
    }
    if (rise >= 0) {
        auto it = std::upper_bound(e.begin(), e.end(), rise);
        for (; it != e.end(); ++it)
            if (cap_.bit(*it, ch)) break;
        if (it != e.end()) {
            const double per = (*it - rise) / cap_.rate;
            parts << QStringLiteral("period %1 (%2)").arg(timeText(per), freqText(1 / per));
        }
    }
    if (cursor_ >= 0) {
        const double d = (i - cursor_) / cap_.rate;
        parts << QStringLiteral("%1 %2 the cursor").arg(timeText(std::fabs(d)), d >= 0 ? QStringLiteral("after") : QStringLiteral("before"));
    }
    return parts.join(QStringLiteral(" · "));
}

void WaveView::wheelEvent(QWheelEvent* e) {
    if (cap_.empty()) return;
    const double steps = e->angleDelta().y() / 120.0;
    if (steps == 0) return;
    zoom(std::pow(1.25, steps), e->position().x());
    emit readout(readoutAt(e->position().toPoint()));
    e->accept();
}

void WaveView::mousePressEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    dragging_ = true;
    moved_ = false;
    dragStart_ = e->pos();
    dragV0_ = v0_;
}

void WaveView::mouseMoveEvent(QMouseEvent* e) {
    if (dragging_) {
        const int dx = e->pos().x() - dragStart_.x();
        if (std::abs(dx) > 3) moved_ = true;
        if (moved_) {
            const double w = v1_ - v0_;
            v0_ = dragV0_ - dx / std::max(1.0, plotRect().width()) * w;
            v1_ = v0_ + w;
            clampView();
            setCursor(Qt::ClosedHandCursor);
            update();
        }
    }
    emit readout(readoutAt(e->pos()));
}

void WaveView::mouseReleaseEvent(QMouseEvent* e) {
    if (e->button() != Qt::LeftButton) return;
    if (dragging_ && !moved_ && !cap_.empty() && plotRect().contains(e->pos())) {
        cursor_ = std::clamp(int(std::floor(sampleAt(e->pos().x()))), 0, cap_.count() - 1);
        update();
        emit readout(readoutAt(e->pos()));
    }
    dragging_ = false;
    unsetCursor();
}

void WaveView::mouseDoubleClickEvent(QMouseEvent*) {
    cursor_ = -1;
    fit();
}

void WaveView::leaveEvent(QEvent*) { emit readout(QString()); }

// --- the page -------------------------------------------------------------------------------------------

LogicPage::LogicPage(Recorder* recorder, QWidget* parent) : QWidget(parent), rec_(recorder) {
    auto s = appSettings();
    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(16, 14, 16, 10);
    outer->setSpacing(14);

    // centre: the traces, the readout, saving
    auto* centre = new QVBoxLayout;
    centre->setSpacing(8);
    view_ = new WaveView;
    view_->setPlaceholder(QStringLiteral("Press Run or Single."));
    centre->addWidget(view_, 1);
    auto* below = new QHBoxLayout;
    readout_ = new QLabel;
    readout_->setObjectName(QStringLiteral("dimText"));
    readout_->setMinimumWidth(200);
    readout_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    save_ = new QPushButton(QStringLiteral("Save capture"));
    save_->setToolTip(QStringLiteral("Into the recording while recording; otherwise as a recording of its own"));
    export_ = new QPushButton(QStringLiteral("Export…"));
    export_->setToolTip(QStringLiteral("CSV, or VCD for PulseView and GTKWave"));
    below->addWidget(readout_, 1);
    below->addWidget(save_);
    below->addWidget(export_);
    centre->addLayout(below);
    outer->addLayout(centre, 1);
    connect(view_, &WaveView::readout, this, [this](const QString& t) {
        readout_->setText(t.isEmpty() ? QStringLiteral("Wheel: zoom · drag: move · click: cursor · double-click: whole capture") : t);
    });
    readout_->setText(QStringLiteral("Wheel: zoom · drag: move · click: cursor · double-click: whole capture"));
    connect(save_, &QPushButton::clicked, this, [this] { saveCapture(); });
    connect(export_, &QPushButton::clicked, this, &LogicPage::exportDialog);

    // right: the board, Run/Stop, Single, then the trigger, the window and the channels
    auto* sideW = new QWidget;
    sideW->setFixedWidth(330);
    auto* side = new QVBoxLayout(sideW);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(10);
    auto* boardRow = new QHBoxLayout;
    boardDot_ = new QLabel;
    boardDot_->setFixedSize(12, 16);
    boardDot_->setObjectName(QStringLiteral("dot"));
    boardText_ = new QLabel;
    boardText_->setWordWrap(true);
    auto* close = new QPushButton(QStringLiteral("Close"));
    close->setObjectName(QStringLiteral("flat"));
    close->setToolTip(QStringLiteral("Back to recording"));
    connect(close, &QPushButton::clicked, this, &LogicPage::closeRequested);
    boardRow->addWidget(boardDot_, 0, Qt::AlignTop);
    boardRow->addWidget(boardText_, 1);
    boardRow->addWidget(close, 0, Qt::AlignTop);
    side->addLayout(boardRow);

    run_ = new QPushButton;
    run_->setObjectName(QStringLiteral("run"));
    run_->setMinimumHeight(52);
    connect(run_, &QPushButton::clicked, this, [this] {
        if (running_ || board_.busy()) stop();
        else run();
    });
    side->addWidget(run_);
    single_ = new QPushButton(QStringLiteral("Single"));
    single_->setMinimumHeight(34);
    single_->setToolTip(QStringLiteral("One capture"));
    connect(single_, &QPushButton::clicked, this, &LogicPage::single);
    side->addWidget(single_);
    status_ = new QLabel;
    status_->setObjectName(QStringLiteral("dimText"));
    status_->setWordWrap(true);
    side->addWidget(status_);

    QBoxLayout* tb = nullptr;
    auto* trig = card(QStringLiteral("Capture"), &tb);
    auto* tg = new QGridLayout;
    tg->setHorizontalSpacing(8);
    tg->setVerticalSpacing(6);
    tb->addLayout(tg);
    mode_ = new QComboBox;
    mode_->addItem(QStringLiteral("Auto"), int(LogicMode::Auto));
    mode_->setItemData(0, QStringLiteral("Wait briefly for the edge, else capture at once"), Qt::ToolTipRole);
    mode_->addItem(QStringLiteral("Normal"), int(LogicMode::Normal));
    mode_->setItemData(1, QStringLiteral("Wait for the edge"), Qt::ToolTipRole);
    mode_->addItem(QStringLiteral("Immediate"), int(LogicMode::Now));
    mode_->setItemData(2, QStringLiteral("Capture at once"), Qt::ToolTipRole);
    mode_->setCurrentIndex(std::max(0, mode_->findData(s.value(QStringLiteral("logic/mode"), 0).toInt())));
    channel_ = new QComboBox;
    edge_ = new QComboBox;
    edge_->addItem(QStringLiteral("Rising"), true);
    edge_->addItem(QStringLiteral("Falling"), false);
    edge_->setCurrentIndex(s.value(QStringLiteral("logic/rising"), true).toBool() ? 0 : 1);
    window_ = new QComboBox;
    LogicBoardInfo full;
    for (double w : logicWindows()) {
        const double rate = logicRateFor(w, full);
        window_->addItem(rate < full.frequency ? QStringLiteral("%1 (%2)").arg(timeText(w), freqText(rate)) : timeText(w), w);
    }
    {
        const double w = s.value(QStringLiteral("logic/window"), 100e-6).toDouble();
        int best = 0;
        for (int i = 0; i < window_->count(); ++i)
            if (std::fabs(window_->itemData(i).toDouble() - w) < std::fabs(window_->itemData(best).toDouble() - w)) best = i;
        window_->setCurrentIndex(best);
    }
    tg->addWidget(new QLabel(QStringLiteral("Trigger")), 0, 0);
    tg->addWidget(mode_, 0, 1, 1, 2);
    tg->addWidget(new QLabel(QStringLiteral("Edge")), 1, 0);
    tg->addWidget(edge_, 1, 1);
    tg->addWidget(channel_, 1, 2);
    tg->addWidget(new QLabel(QStringLiteral("Window")), 2, 0);
    tg->addWidget(window_, 2, 1, 1, 2);
    tg->setColumnStretch(1, 1);
    tg->setColumnStretch(2, 1);
    side->addWidget(trig);

    QBoxLayout* cb = nullptr;
    auto* chans = card(QStringLiteral("Channels"), &cb);
    auto* cg = new QGridLayout;
    cg->setHorizontalSpacing(8);
    cg->setVerticalSpacing(4);
    cb->addLayout(cg);
    const QStringList saved = s.value(QStringLiteral("logic/names")).toStringList();
    const int mask = s.value(QStringLiteral("logic/shown"), 0xFF).toInt();
    for (int c = 0; c < kLogicChannels; ++c) {
        auto* box = new QCheckBox;
        box->setChecked((mask >> c) & 1);
        box->setToolTip(QStringLiteral("Show CH%1").arg(c + 1));
        auto* edit = new QLineEdit(c < saved.size() && !saved[c].isEmpty() ? saved[c] : QStringLiteral("CH%1").arg(c + 1));
        edit->setPlaceholderText(QStringLiteral("CH%1").arg(c + 1));
        edit->setMaxLength(24);
        auto* input = new QLabel(QStringLiteral("CH%1").arg(c + 1));
        input->setObjectName(QStringLiteral("dimText"));
        cg->addWidget(box, c, 0);
        cg->addWidget(input, c, 1);
        cg->addWidget(edit, c, 2);
        shownBoxes_.push_back(box);
        nameEdits_.push_back(edit);
        connect(box, &QCheckBox::toggled, this, [this] {
            view_->setShown(shown());
            saveSettings();
        });
        connect(edit, &QLineEdit::textChanged, this, [this, c] {
            view_->setNames(names());
            channel_->setItemText(c, names()[c]);
            saveSettings();
        });
    }
    cg->setColumnStretch(2, 1);
    side->addWidget(chans);
    side->addStretch(1);
    outer->addWidget(sideW);

    for (int c = 0; c < kLogicChannels; ++c) channel_->addItem(names()[c], c);
    channel_->setCurrentIndex(std::clamp(s.value(QStringLiteral("logic/channel"), 0).toInt(), 0, kLogicChannels - 1));
    view_->setNames(names());
    view_->setShown(shown());
    for (QComboBox* b : {mode_, channel_, edge_, window_})
        connect(b, &QComboBox::activated, this, [this] {
            saveSettings();
            updateUi();
            // a capture waiting for the old trigger: wait for the new one
            if (board_.busy() && running_) board_.cancel();
        });

    connect(&board_, &LogicBoard::ready, this, [this] {
        stateText_.clear();
        updateUi();
    });
    connect(&board_, &LogicBoard::stateText, this, [this](const QString& t) {
        stateText_ = t;
        updateUi();
    });
    connect(&board_, &LogicBoard::captured, this, [this](const LogicCapture& c) {
        LogicCapture cc = c;
        cc.names = names();
        cc.enabled = shown();
        view_->setCapture(cc);
        ++captures_;
        ++rateN_;
        stateText_.clear();
        if (running_) QTimer::singleShot(0, this, &LogicPage::again);
        updateUi();
    });
    connect(&board_, &LogicBoard::cancelled, this, [this] {
        stateText_.clear();
        if (running_) QTimer::singleShot(0, this, &LogicPage::again);
        updateUi();
    });
    connect(&board_, &LogicBoard::failed, this, [this](const QString& t) {
        running_ = false;
        stateText_ = t;
        updateUi();
    });
    updateUi();
}

LogicPage::~LogicPage() { board_.close(); }

void LogicPage::enter(const QString& port) {
    if (board_.isOpen() && board_.port() == port) return;
    running_ = false;
    board_.close();
    stateText_.clear();
    if (!port.isEmpty()) {
        QString err;
        if (!board_.open(port, &err)) stateText_ = err;
        else stateText_ = QStringLiteral("Connecting…");
    }
    updateUi();
}

void LogicPage::leave() {
    running_ = false;
    board_.close();
    stateText_.clear();
    updateUi();
}

void LogicPage::showCapture(const LogicCapture& c) {
    stop();
    view_->setCapture(c);
    // the saved names and channels shown come with the capture
    for (int ch = 0; ch < kLogicChannels; ++ch) {
        QSignalBlocker b1(nameEdits_[size_t(ch)]), b2(shownBoxes_[size_t(ch)]);
        nameEdits_[size_t(ch)]->setText(c.name(ch));
        shownBoxes_[size_t(ch)]->setChecked((c.enabled >> ch) & 1);
        channel_->setItemText(ch, c.name(ch));
    }
    updateUi();
}

LogicSettings LogicPage::settings() const {
    LogicSettings s;
    s.mode = LogicMode(mode_->currentData().toInt());
    s.channel = channel_->currentData().toInt();
    s.rising = edge_->currentData().toBool();
    s.window = window_->currentData().toDouble();
    return s;
}

QStringList LogicPage::names() const {
    QStringList n;
    for (int c = 0; c < kLogicChannels; ++c) {
        const QString t = c < int(nameEdits_.size()) ? nameEdits_[size_t(c)]->text().trimmed() : QString();
        n << (t.isEmpty() ? QStringLiteral("CH%1").arg(c + 1) : t);
    }
    return n;
}

quint8 LogicPage::shown() const {
    quint8 m = 0;
    for (int c = 0; c < int(shownBoxes_.size()); ++c)
        if (shownBoxes_[size_t(c)]->isChecked()) m |= quint8(1u << c);
    return m;
}

void LogicPage::saveSettings() {
    QSettings q = appSettings();
    q.setValue(QStringLiteral("logic/names"), names());
    q.setValue(QStringLiteral("logic/shown"), int(shown()));
    q.setValue(QStringLiteral("logic/mode"), mode_->currentData().toInt());
    q.setValue(QStringLiteral("logic/channel"), channel_->currentData().toInt());
    q.setValue(QStringLiteral("logic/rising"), edge_->currentData().toBool());
    q.setValue(QStringLiteral("logic/window"), window_->currentData().toDouble());
}

void LogicPage::run() {
    if (!board_.isReady() || running_) return;
    running_ = true;
    rateT0_ = wallNow();
    rateN_ = 0;
    if (!board_.busy()) again();
    updateUi();
}

void LogicPage::again() {
    if (!running_ || board_.busy() || !board_.isReady()) return;
    board_.acquire(settings(), names(), shown());
    updateUi();
}

void LogicPage::stop() {
    running_ = false;
    board_.cancel();
    updateUi();
}

void LogicPage::single() {
    if (!board_.isReady() || board_.busy()) return;
    running_ = false;
    board_.acquire(settings(), names(), shown());
    updateUi();
}

void LogicPage::updateUi() {
    const bool ready = board_.isReady();
    const bool busy = running_ || (ready && board_.busy());
    if (board_.isOpen()) {
        boardText_->setText(QStringLiteral("<b>%1</b>").arg(board_.describe().toHtmlEscaped()));
        setDot(boardDot_, ready ? "ok" : "off");
    } else if (view_->capture().empty() || view_->capture().port.isEmpty()) {
        boardText_->setText(QStringLiteral("No logic analyser board found."));
        setDot(boardDot_, "warn");
    } else {
        boardText_->setText(QStringLiteral("Saved capture (%1).").arg(isoLocal(view_->capture().t).left(19).replace(QLatin1Char('T'), QLatin1Char(' '))));
        setDot(boardDot_, "off");
    }
    run_->setText(busy ? QStringLiteral("■  Stop") : QStringLiteral("▶  Run"));
    run_->setProperty("recording", busy);
    run_->style()->unpolish(run_);
    run_->style()->polish(run_);
    run_->setEnabled(ready || busy);
    single_->setEnabled(ready && !busy);
    const bool now = LogicMode(mode_->currentData().toInt()) == LogicMode::Now;
    channel_->setEnabled(!now);
    edge_->setEnabled(!now);
    save_->setEnabled(!view_->capture().empty());
    export_->setEnabled(!view_->capture().empty());
    QString st = stateText_;
    if (running_ && st.isEmpty()) st = QStringLiteral("Running");
    if (running_ && rateN_ > 1) {
        const double dt = wallNow() - rateT0_;
        if (dt > 0.5) st += QStringLiteral(" · %1 captures/s").arg(rateN_ / dt, 0, 'f', 1);
    }
    if (!busy && st.isEmpty() && !view_->capture().empty()) st = logicHeadline(view_->capture());
    status_->setText(st);
}

bool LogicPage::saveCapture(QString* where) {
    LogicCapture c = view_->capture();
    if (c.empty()) return false;
    c.names = names();
    c.enabled = shown();
    QString err, folder;
    if (rec_ && rec_->isRecording()) {
        if (!rec_->addLogic(c, &err)) {
            emit message(err);
            return false;
        }
        emit message(QStringLiteral("Capture added to the recording."));
        if (where) *where = rec_->sessionFolder();
        return true;
    }
    if (!saveLogicRecording(c, QStringLiteral("logic"), &folder, &err)) {
        emit message(err);
        return false;
    }
    emit message(QStringLiteral("Saved: %1").arg(QDir::toNativeSeparators(folder)));
    if (where) *where = folder;
    return true;
}

void LogicPage::exportDialog() {
    LogicCapture c = view_->capture();
    if (c.empty()) return;
    c.names = names();
    c.enabled = shown();
    QString filter;
    const QString f = QFileDialog::getSaveFileName(this, QStringLiteral("Export the capture"), QDir(workspaceDir()).filePath(stampName(c.t) + QStringLiteral("-logic.vcd")),
                                                   QStringLiteral("VCD for PulseView or GTKWave (*.vcd);;CSV, one row per change (*.csv)"), &filter);
    if (f.isEmpty()) return;
    QFile out(f);
    const bool csv = f.endsWith(QLatin1String(".csv"), Qt::CaseInsensitive) || filter.startsWith(QLatin1String("CSV"));
    if (!out.open(QIODevice::WriteOnly) || out.write(csv ? logicCsv(c) : logicVcd(c)) < 0) {
        emit message(QStringLiteral("Cannot write %1").arg(f));
        return;
    }
    emit message(QStringLiteral("Written: %1").arg(QDir::toNativeSeparators(f)));
}

QJsonObject LogicPage::controlCommand(const QJsonObject& req) {
    auto fail = [](const QString& t, bool notOpen = false) {
        QJsonObject o{{QStringLiteral("ok"), false}, {QStringLiteral("error"), t}};
        if (notOpen) o.insert(QStringLiteral("not_open"), true);
        return o;
    };
    if (!board_.isOpen()) return fail(QStringLiteral("the logic view is not open"), true);
    if (!board_.isReady()) return fail(QStringLiteral("the board is not ready"));
    // stop a running view; one capture with what was asked for
    running_ = false;
    if (board_.busy()) {
        board_.cancel();
        QEventLoop loop;
        QTimer poll;
        connect(&poll, &QTimer::timeout, &loop, [&] {
            if (!board_.busy()) loop.quit();
        });
        poll.start(10);
        QTimer::singleShot(3000, &loop, &QEventLoop::quit);
        loop.exec();
    }
    LogicSettings s = settings();
    if (req.value(QStringLiteral("now")).toBool()) s.mode = LogicMode::Now;
    else if (req.contains(QStringLiteral("trigger"))) {
        s.mode = LogicMode::Normal;
        s.channel = std::clamp(req.value(QStringLiteral("trigger")).toInt(1) - 1, 0, kLogicChannels - 1);
    } else {
        s.mode = LogicMode::Auto;
    }
    if (req.contains(QStringLiteral("falling"))) s.rising = !req.value(QStringLiteral("falling")).toBool();
    if (req.contains(QStringLiteral("window_us"))) s.window = req.value(QStringLiteral("window_us")).toDouble() * 1e-6;
    QStringList n = names();
    const QJsonArray given = req.value(QStringLiteral("names")).toArray();
    for (int c = 0; c < given.size() && c < kLogicChannels; ++c)
        if (!given[c].toString().isEmpty()) n[c] = given[c].toString();
    LogicCapture c;
    QString err;
    const int waitMs = int(req.value(QStringLiteral("wait_s")).toDouble(10) * 1000);
    updateUi();
    if (!board_.capture(s, n, &c, &err, waitMs)) {
        updateUi();
        return fail(err);
    }
    c.enabled = shown();
    view_->setCapture(c);
    updateUi();
    QJsonObject o = logicSummaryJson(c);
    o.insert(QStringLiteral("ok"), true);
    o.insert(QStringLiteral("summary"), logicSummaryText(c));
    if (req.contains(QStringLiteral("name"))) {
        QString where;
        if (rec_ && rec_->isRecording()) {
            if (rec_->addLogic(c, &err)) where = rec_->sessionFolder();
        } else if (saveLogicRecording(c, req.value(QStringLiteral("name")).toString(), &where, &err)) {
        }
        if (where.isEmpty()) return fail(err);
        o.insert(QStringLiteral("saved"), where);
    }
    return o;
}

}  // namespace lt::gui
