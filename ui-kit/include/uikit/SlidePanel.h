#pragma once

#include <QHBoxLayout>
#include <QPixmap>
#include <QPointer>
#include <QScrollArea>
#include <QWidget>

class QLabel;
class QVariantAnimation;
class QVBoxLayout;

namespace uikit {

class FramelessWindow;

// The part of a sheet between its title and its buttons. It asks for its content's
// full height and, when the window can't give that, scrolls behind soft edge fades,
// so the buttons below it always stay in view.
class SheetBody : public QScrollArea {
    Q_OBJECT
public:
    // Takes body as its content.
    explicit SheetBody(QWidget* body, QWidget* parent = nullptr);
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void keepContentHeight();
};

// A sheet's row of buttons. Buttons keep room around their body for the focus
// ring; the row reaches that far past its flush edges, so the bodies, not the
// room, line up with the content above.
class ButtonRow : public QHBoxLayout {
public:
    explicit ButtonRow(Qt::Edges flush = Qt::LeftEdge | Qt::RightEdge);
    void setGeometry(const QRect& rect) override;

private:
    Qt::Edges flush_;
};

// Overlay below the title bar. A Sheet drops from the title bar over a scrim; a
// Surface rises from the bottom edge and covers everything. The title bar stays
// in view in both, and only the panel's position animates.
//
// One at a time, as on macOS: while a panel is up, the window's shortcuts, toolbar
// and app menu don't reach anything behind it, so nothing else can open on top.
// A panel can still put a question of its own over itself.
class SlidePanel : public QWidget {
    Q_OBJECT
public:
    enum class Mode { Sheet, Surface };

    SlidePanel(Mode mode, FramelessWindow* host);
    ~SlidePanel() override;
    FramelessWindow* host() const { return host_; }
    Mode mode() const { return mode_; }

    void setContent(QWidget* content);
    // A sheet's width, when its content needs more than the usual; it still fits the window.
    void setSheetWidth(int width) { sheetWidth_ = width; }
    void slideOpen();
    void slideClosed();
    // Esc or a click outside: emits dismissed, or closes when nothing listens.
    void dismiss();
    bool isOpen() const { return open_; }
    // Open and done sliding: the live widgets show and take keys.
    bool isLanded() const;
    // The panel in front on window, or null.
    static SlidePanel* topOpen(const QWidget* window);
    // Held, panels asked to open wait, and open in order once it's let go. The
    // passcode lock holds them so nothing slides over its cover.
    static void setHeld(bool held);
    static bool isHeld();
    // For sheets with nothing to lose; forms and questions stay put.
    void setDismissOnClickOutside(bool dismiss) { dismissOnClickOutside_ = dismiss; }

signals:
    void dismissed();
    void opened();  // landed; the live widgets can take focus
    void openChanged(bool open);  // as soon as it starts opening or closing

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    void animateTo(qreal target);
    void beginOpen();
    // Fits the window; a sheet whose content grew or shrank eases to its new height.
    void place(bool ease = false);
    void takeSnapshots();
    void finishSlide();
    QRect frameRect(qreal progress) const;

    Mode mode_;
    FramelessWindow* host_;
    QWidget* frame_;
    QVBoxLayout* frameLayout_;
    QVariantAnimation* slide_;
    QPixmap backdrop_;
    QPixmap panelShot_;
    QPointer<QWidget> returnFocus_;
    qreal progress_ = 0;
    bool open_ = false;
    bool waiting_ = false;  // asked to open while held
    QVariantAnimation* fit_ = nullptr;
    bool dismissOnClickOutside_ = false;
    static constexpr int kDefaultSheetWidth = 520;
    int sheetWidth_ = kDefaultSheetWidth;
};

// Rounded inset group of label + control rows, like macOS System Settings.
class FormGroup : public QWidget {
    Q_OBJECT
public:
    explicit FormGroup(QWidget* parent = nullptr);

    // Each returns the row, so it can be hidden.
    QWidget* addRow(const QString& label, QWidget* control);
    QWidget* addRow(const QString& label, QLayout* controls);
    // A System Settings row: the label, and a short hint under it, on the left;
    // the control at the right edge.
    QWidget* addSettingRow(const QString& label, QWidget* control, const QString& hint = {});
    QWidget* addSettingRow(const QString& label, QLayout* controls, const QString& hint = {});
    int labelWidth() const;  // the group's label column
    // At least this wide, so groups stacked on one page line their controls up.
    void setMinimumLabelWidth(int width);

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QVBoxLayout* rows_;
    QList<QLabel*> labels_;
    QList<QWidget*> rowWidgets_;  // in order, for the hairlines between them
    int minimumLabel_ = 0;
    void fitLabels();
};

}  // namespace uikit
