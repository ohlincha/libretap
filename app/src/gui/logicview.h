#pragma once
// The logic analyser page: the eight channels as traces (zoom with the wheel, drag to pan, double-click to see
// all, click to set a cursor), a one-line summary under each trace and a readout of the pulse under the mouse;
// on the right Run/Stop (repeat captures like a scope), Single, the trigger, the time window and the channels'
// names. Save capture puts it into the running recording (or a recording of its own); Export writes CSV or VCD.
#include <QJsonObject>
#include <QWidget>

#include <vector>

#include "core/logic.h"
#include "core/logicboard.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace lt {
class Recorder;
}

namespace lt::gui {

class WaveView : public QWidget {
    Q_OBJECT
public:
    explicit WaveView(QWidget* parent = nullptr);
    void setCapture(const LogicCapture& c);      // keeps the zoom when the window length is the same
    const LogicCapture& capture() const { return cap_; }
    void setNames(const QStringList& names);
    void setShown(quint8 mask);
    void setPlaceholder(const QString& t) { placeholder_ = t; update(); }
    void fit();
    void zoom(double factor, double atX = -1);   // > 1: closer
    double visibleSamples() const { return v1_ - v0_; }
    QString readoutAt(const QPoint& p) const;    // the pulse under that point, in words
    QSize minimumSizeHint() const override { return {420, 260}; }

signals:
    void readout(const QString& text);

protected:
    void paintEvent(QPaintEvent*) override;
    void wheelEvent(QWheelEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseDoubleClickEvent(QMouseEvent* e) override;
    void leaveEvent(QEvent* e) override;

private:
    QRectF plotRect() const;
    std::vector<int> lanes() const;              // the channels shown, in order
    double xOf(double sample) const;
    double sampleAt(double x) const;
    void clampView();
    LogicCapture cap_;
    std::vector<std::vector<int>> edges_;        // per channel
    std::vector<QString> summaries_;
    double v0_ = 0, v1_ = 1;                     // visible samples
    int cursor_ = -1;
    QString placeholder_;
    bool dragging_ = false, moved_ = false;
    QPoint dragStart_;
    double dragV0_ = 0;
};

class LogicPage : public QWidget {
    Q_OBJECT
public:
    explicit LogicPage(Recorder* recorder, QWidget* parent = nullptr);
    ~LogicPage() override;
    // Opens the board ("sim": the simulated board; empty: none found) and shows the page's controls for it.
    void enter(const QString& port);
    void leave();                                // stops and lets the port go
    bool isActive() const { return board_.isOpen(); }
    void showCapture(const LogicCapture& c);     // a saved capture (from a recording)
    void run();
    void stop();
    void single();
    bool running() const { return running_; }
    bool saveCapture(QString* where = nullptr);
    LogicBoard& board() { return board_; }
    WaveView* view() const { return view_; }
    // The control socket's "logic": one capture with this board (see LibreTapCLI logic).
    QJsonObject controlCommand(const QJsonObject& req);

signals:
    void closeRequested();
    void message(const QString& text);

private:
    LogicSettings settings() const;
    QStringList names() const;
    quint8 shown() const;
    void again();
    void updateUi();
    void saveSettings();
    void exportDialog();

    Recorder* rec_;
    LogicBoard board_;
    bool running_ = false;
    int captures_ = 0;
    double rateT0_ = 0;
    int rateN_ = 0;
    QString stateText_;
    WaveView* view_ = nullptr;
    QLabel *boardDot_ = nullptr, *boardText_ = nullptr, *status_ = nullptr, *readout_ = nullptr;
    QPushButton *run_ = nullptr, *single_ = nullptr, *save_ = nullptr, *export_ = nullptr;
    QComboBox *mode_ = nullptr, *channel_ = nullptr, *edge_ = nullptr, *window_ = nullptr;
    std::vector<QCheckBox*> shownBoxes_;
    std::vector<QLineEdit*> nameEdits_;
};

}  // namespace lt::gui
