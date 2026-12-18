#include "uikit/SlidePanel.h"
#include "uikit/SegmentedControl.h"

#include <QAbstractScrollArea>
#include <QAction>
#include <QApplication>
#include <QCoreApplication>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMetaMethod>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QShortcut>
#include <QVBoxLayout>
#include <QVariantAnimation>

#include "uikit/EdgeFade.h"
#include "uikit/FramelessWindow.h"
#include "uikit/Motion.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"
#include "uikit/WindowDots.h"

namespace uikit {
namespace {

constexpr int kFormRowMinHeight = 36;
constexpr int kLabelWidth = metric::formLabel;
constexpr qreal kScrimAlpha = 0.35;

class PanelFrame : public QWidget {
public:
    PanelFrame(SlidePanel::Mode mode, QWidget* parent) : QWidget(parent), mode_(mode) {
        setAttribute(Qt::WA_NoSystemBackground);
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        if (mode_ == SlidePanel::Mode::Surface) {
            p.fillRect(rect(), color(Token::BgGrouped));  // light, a gray page under white cards
            return;
        }
        // Square at the top, where it meets the title bar.
        p.setRenderHint(QPainter::Antialiasing);
        const int r = metric::radiusPopover;
        QPainterPath path;
        // Half a pixel in, so the hairline covers one row of pixels instead of two at half strength.
        path.addRoundedRect(QRectF(rect()).adjusted(0.5, -2 * r, -0.5, -0.5), r, r);
        p.setPen(QPen(color(Token::Separator), metric::hairline));
        p.setBrush(color(Token::BgElevated));
        p.drawPath(path);
    }

private:
    SlidePanel::Mode mode_;
};

// Every panel that's open or waiting to, in the order they were asked for; the
// last open one on a window is in front.
QList<QPointer<SlidePanel>>& panels() {
    static QList<QPointer<SlidePanel>> all;
    return all;
}
bool held = false;

bool inside(const QWidget* outer, const QObject* object) {
    for (auto* w = qobject_cast<const QWidget*>(object); w; w = w->parentWidget())
        if (w == outer) return true;
    return false;
}

// A panel's own shortcuts still work, like a Ctrl+F of its own.
bool panelOwns(const SlidePanel* panel, const QKeyEvent* key) {
    const QKeySequence typed(key->keyCombination());
    for (const QShortcut* s : panel->findChildren<QShortcut*>())
        if (s->isEnabled() && s->keys().contains(typed)) return true;
    for (const QAction* a : panel->findChildren<QAction*>())
        if (a->isEnabled() && a->shortcuts().contains(typed)) return true;
    return false;
}

// Keeps what's behind a panel out of reach while it's up: the window's
// shortcuts, its toolbar and the keyboard focus.
class PanelGate : public QObject {
public:
    PanelGate() { qApp->installEventFilter(this); }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        switch (event->type()) {
        case QEvent::ShortcutOverride: {
            // Taken as a plain key, so it goes to the panel and not to a window shortcut.
            auto* widget = qobject_cast<QWidget*>(watched);
            SlidePanel* top = widget ? SlidePanel::topOpen(widget->window()) : nullptr;
            const auto* key = static_cast<QKeyEvent*>(event);
            if (top && inside(top, widget) && !panelOwns(top, key)) event->accept();  // the widget still sees it
            break;
        }
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick: {
            // The toolbar stays in view but asleep; only the window dots answer.
            auto* widget = qobject_cast<QWidget*>(watched);
            auto* window = widget ? qobject_cast<FramelessWindow*>(widget->window()) : nullptr;
            if (!window || !SlidePanel::topOpen(window)) break;
            TitleBar* bar = window->titleBar();
            if (widget != bar && inside(bar, widget) && !inside(bar->dots(), widget)) return true;
            break;
        }
        case QEvent::FocusIn: {
            // Back from a native file picker, focus can land behind the panel; it
            // goes back to the panel, so Space can't press a toolbar button.
            auto* widget = qobject_cast<QWidget*>(watched);
            if (!widget || widget->isWindow()) break;
            SlidePanel* top = SlidePanel::topOpen(widget->window());
            if (top && !SlidePanel::isHeld() && !inside(top, widget))
                QMetaObject::invokeMethod(top, [p = QPointer<SlidePanel>(top)] {
                    QWidget* focused = QApplication::focusWidget();
                    if (p && p->isOpen() && !SlidePanel::isHeld() && focused && focused->window() == p->window() &&
                        !inside(p, focused))
                        p->setFocus();
                }, Qt::QueuedConnection);
            break;
        }
        default: break;
        }
        return QObject::eventFilter(watched, event);
    }
};

}  // namespace

SheetBody::SheetBody(QWidget* body, QWidget* parent) : QScrollArea(parent) {
    setFrameShape(QFrame::NoFrame);
    setWidgetResizable(true);
    // Sideways only when a window is narrower than the sheet's fields; a sheet never grows past its window.
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    viewport()->setAutoFillBackground(false);
    setWidget(body);
    // After setWidget, which turns it on: filled, the body is a window-colored band
    // on the sheet in dark mode.
    body->setAutoFillBackground(false);
    // A scroll area isn't told when its content changes size, so its cached hint
    // would go stale and the sheet wouldn't re-measure.
    body->installEventFilter(this);
    EdgeFade::install(this, Token::BgElevated, Qt::Vertical);
}

QSize SheetBody::sizeHint() const {
    QWidget* content = widget();
    if (!content) return QScrollArea::sizeHint();
    const int w = qMax(viewport()->width(), content->minimumSizeHint().width());
    QLayout* layout = content->layout();
    const int h = layout && layout->hasHeightForWidth() ? layout->totalHeightForWidth(w) : content->sizeHint().height();
    return {content->sizeHint().width(), h};
}

// As small as the window needs; past that it scrolls.
QSize SheetBody::minimumSizeHint() const { return {0, 0}; }

bool SheetBody::eventFilter(QObject* watched, QEvent* event) {
    if (watched == widget() && event->type() == QEvent::LayoutRequest) {
        keepContentHeight();
        updateGeometry();
    }
    return QScrollArea::eventFilter(watched, event);
}

void SheetBody::resizeEvent(QResizeEvent* event) {
    keepContentHeight();
    QScrollArea::resizeEvent(event);
}

// Short of room, the content scrolls at its full height rather than squeezing its
// fields down to their least.
void SheetBody::keepContentHeight() {
    QWidget* content = widget();
    if (!content) return;
    const int h = sizeHint().height();
    if (content->minimumHeight() != h) content->setMinimumHeight(h);
}

ButtonRow::ButtonRow(Qt::Edges flush) : flush_(flush) {
    setContentsMargins(0, 0, 0, 0);
    setSpacing(metric::buttonSpacing);
}

void ButtonRow::setGeometry(const QRect& rect) {
    // Layout margins can't be negative, so the row widens itself.
    QHBoxLayout::setGeometry(rect.adjusted(flush_ & Qt::LeftEdge ? -metric::focusInset : 0, 0,
                                           flush_ & Qt::RightEdge ? metric::focusInset : 0, 0));
}

SlidePanel::SlidePanel(Mode mode, FramelessWindow* host)
    : QWidget(host),
      mode_(mode),
      host_(host),
      frame_(new PanelFrame(mode, this)),
      frameLayout_(new QVBoxLayout(frame_)),
      slide_(new QVariantAnimation(this)) {
    static PanelGate* gate = new PanelGate;  // one for the app, kept for its lifetime
    Q_UNUSED(gate);
    frameLayout_->setContentsMargins(0, 0, 0, 0);
    setFocusPolicy(Qt::StrongFocus);
    hide();
    slide_->setDuration(metric::motionPanel);
    connect(slide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        progress_ = value.toReal();
        update();
    });
    connect(slide_, &QVariantAnimation::finished, this, &SlidePanel::finishSlide);
    host_->installEventFilter(this);
    frame_->installEventFilter(this);
}

SlidePanel::~SlidePanel() { panels().removeAll(this); }

bool SlidePanel::isLanded() const {
    return open_ && !waiting_ && isVisible() && frame_->isVisible() && slide_->state() != QAbstractAnimation::Running;
}

SlidePanel* SlidePanel::topOpen(const QWidget* window) {
    const auto& all = panels();
    for (auto it = all.crbegin(); it != all.crend(); ++it)
        if (*it && (*it)->open_ && !(*it)->waiting_ && (*it)->host_ == window) return *it;
    return nullptr;
}

void SlidePanel::setHeld(bool hold) {
    if (held == hold) return;
    held = hold;
    if (held) return;
    const auto waiting = panels();  // in the order they were asked for
    for (const QPointer<SlidePanel>& p : waiting)
        if (p && p->waiting_) {
            p->waiting_ = false;
            p->beginOpen();
        }
}

bool SlidePanel::isHeld() { return held; }

void SlidePanel::setContent(QWidget* content) { frameLayout_->addWidget(content); }

// Moving live widgets repaints everything beneath them, including every visible
// grid cell. Slide still images instead and swap the real panel back on landing.
void SlidePanel::takeSnapshots() {
    const int top = host_->titleBar()->height();
    frame_->setGeometry(frameRect(1.0));
    frame_->layout()->activate();
    panelShot_ = frame_->grab();
    // Hiding would pass the focus to whatever is next in the chain. A grid with no
    // current row takes its first row then, and scrolls there; so drop it instead.
    if (QWidget* focused = QApplication::focusWidget(); focused && (focused == this || isAncestorOf(focused)))
        focused->clearFocus();
    hide();
    backdrop_ = host_->grab(QRect(0, top, host_->width(), host_->height() - top));
    show();
    frame_->hide();
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    if (open_ && !held) setFocus();
}

void SlidePanel::finishSlide() {
    panelShot_ = QPixmap();
    backdrop_ = QPixmap();
    setAttribute(Qt::WA_OpaquePaintEvent, false);
    if (!open_) {
        hide();
        if (held) return;  // the lock's field keeps the keyboard
        // Back where it was; if that went, or sits behind a panel still up, to that panel.
        SlidePanel* below = topOpen(host_);
        QWidget* back = returnFocus_;
        if (back && (!back->isVisible() || (below && !inside(below, back)))) back = nullptr;
        if (back) back->setFocus();
        else if (below) below->setFocus();
        else host_->setFocus();
        return;
    }
    place();
    frame_->show();
    if (!held) setFocus();
    update();
    emit opened();
}

void SlidePanel::animateTo(qreal target) {
    // A reversal mid-slide keeps the snapshots it already has.
    if (slide_->state() != QAbstractAnimation::Running) takeSnapshots();
    slide_->stop();
    if (fit_) fit_->stop();
    slide_->setEasingCurve(target > 0 ? QEasingCurve::OutCubic : QEasingCurve::InCubic);
    slide_->setDuration(motionMs(metric::motionPanel));  // at once with Windows' animations off
    slide_->setStartValue(progress_);
    slide_->setEndValue(target);
    slide_->start();
}

void SlidePanel::slideOpen() {
    const bool was = open_;
    open_ = true;
    if (!was) {
        panels().removeAll(this);
        panels().append(this);
        emit openChanged(true);
    }
    if (held) {
        waiting_ = true;  // opens when the hold lets go
        return;
    }
    beginOpen();
}

void SlidePanel::beginOpen() {
    returnFocus_ = host_->focusWidget();
    const int top = host_->titleBar()->height();
    setGeometry(0, top, host_->width(), host_->height() - top);
    show();
    raise();
    setFocus();
    animateTo(1.0);
}

void SlidePanel::slideClosed() {
    const bool was = open_;
    open_ = false;
    if (was) {
        panels().removeAll(this);
        emit openChanged(false);
    }
    if (waiting_) {  // closed before it ever showed
        waiting_ = false;
        return;
    }
    animateTo(0.0);
}

QRect SlidePanel::frameRect(qreal progress) const {
    if (mode_ == Mode::Surface)
        return {0, qRound(height() * (1.0 - progress)), width(), height()};
    const int w = qMin(sheetWidth_, width() - 2 * metric::s24);
    // Measured at the width it gets, so wrapped text has all its lines.
    const QLayout* layout = frame_->layout();
    const int wanted = layout && layout->hasHeightForWidth() ? layout->totalHeightForWidth(w) : frame_->sizeHint().height();
    // Never taller than the window: the sheet's body scrolls instead.
    const int h = qMin(wanted, height() - metric::s24);
    return {(width() - w) / 2, -qRound(h * (1.0 - progress)), w, h};
}

void SlidePanel::place(bool ease) {
    const int top = host_->titleBar()->height();
    setGeometry(0, top, host_->width(), host_->height() - top);
    const QRect target = frameRect(progress_);
    if (!ease || mode_ != Mode::Sheet || !frame_->isVisible() || frame_->geometry().height() == target.height()) {
        if (fit_) fit_->stop();
        frame_->setGeometry(target);
        return;
    }
    if (!fit_) {
        fit_ = new QVariantAnimation(this);
        fit_->setDuration(metric::motionHover);
        fit_->setEasingCurve(QEasingCurve::OutCubic);
        connect(fit_, &QVariantAnimation::valueChanged, this,
                [this](const QVariant& value) { frame_->setGeometry(value.toRect()); });
    }
    if (fit_->state() == QAbstractAnimation::Running && fit_->endValue().toRect() == target) return;
    fit_->stop();
    fit_->setStartValue(frame_->geometry());
    fit_->setEndValue(target);
    fit_->start();
}

bool SlidePanel::eventFilter(QObject* watched, QEvent* event) {
    // Content grew or shrank, e.g. an inline error appeared or a hint wrapped.
    if (watched == frame_ && event->type() == QEvent::LayoutRequest && isVisible() &&
        slide_->state() != QAbstractAnimation::Running)
        place(true);
    if (watched == host_ && event->type() == QEvent::Resize && isVisible()) {
        // Snapshots no longer fit, so land at once.
        if (slide_->state() == QAbstractAnimation::Running) slide_->setCurrentTime(slide_->duration());
        place();
    }
    return QWidget::eventFilter(watched, event);
}

// A panel with nothing of its own to do on Esc just closes, as its Cancel would.
void SlidePanel::dismiss() {
    if (isSignalConnected(QMetaMethod::fromSignal(&SlidePanel::dismissed))) emit dismissed();
    else slideClosed();
}

void SlidePanel::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) dismiss();
    else QWidget::keyPressEvent(event);
}

void SlidePanel::mousePressEvent(QMouseEvent* event) {
    if (dismissOnClickOutside_ && open_ && !frame_->geometry().contains(event->position().toPoint())) dismiss();
    else QWidget::mousePressEvent(event);
}

void SlidePanel::paintEvent(QPaintEvent*) {
    QPainter p(this);
    if (!backdrop_.isNull()) {
        // Source keeps the backdrop's alpha, so Mica still shows through.
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.drawPixmap(0, 0, backdrop_);
        p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    }
    if (mode_ == Mode::Sheet) {
        QColor scrim = color(Token::Scrim);
        scrim.setAlphaF(kScrimAlpha * progress_);
        p.fillRect(rect(), scrim);
    }
    if (!panelShot_.isNull()) p.drawPixmap(frameRect(progress_).topLeft(), panelShot_);
}

FormGroup::FormGroup(QWidget* parent) : QWidget(parent), rows_(new QVBoxLayout(this)) {
    // No padding above the first row or below the last: each row centers itself, so
    // extra room there would sit its content off-center in the group.
    rows_->setContentsMargins(metric::s12, 0, metric::s8, 0);
    rows_->setSpacing(0);
}

QWidget* FormGroup::addRow(const QString& label, QWidget* control) {
    auto* layout = new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(control);
    return addRow(label, layout);
}

QWidget* FormGroup::addRow(const QString& label, QLayout* controls) {
    auto* row = new QHBoxLayout;
    // The same room above and below as a settings row, so fields don't crowd the hairlines.
    row->setContentsMargins(0, metric::s4, 0, metric::s4);
    row->setSpacing(metric::s8);
    auto* text = new QLabel(label, this);
    row->addWidget(text);
    // One label column per group: as wide as its longest label, so controls line up
    // and no label is cut short.
    labels_.append(text);
    fitLabels();
    row->addLayout(controls, 1);
    auto* holder = new QWidget(this);
    holder->setMinimumHeight(kFormRowMinHeight);
    holder->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    holder->setLayout(row);
    rows_->addWidget(holder);
    rowWidgets_.append(holder);
    return holder;
}

QWidget* FormGroup::addSettingRow(const QString& label, QWidget* control, const QString& hint) {
    auto* layout = new QHBoxLayout;
    // Switches and pop-ups keep a focus-ring margin around their body; a segmented
    // control draws to its edge, so it gets the same margin and the bodies line up.
    layout->setProperty("rightInset", qobject_cast<SegmentedControl*>(control) ? metric::focusInset : 0);
    layout->addWidget(control);
    return addSettingRow(label, layout, hint);
}

QWidget* FormGroup::addSettingRow(const QString& label, QLayout* controls, const QString& hint) {
    auto* holder = new QWidget(this);
    auto* grid = new QGridLayout(holder);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(metric::s16);
    // The label and its hint are one block, centered in the row beside the control.
    // It keeps the even row's room above and below, so a hint that wraps grows the row.
    auto* words = new QVBoxLayout;
    words->setContentsMargins(0, metric::s8, 0, metric::s8);
    words->setSpacing(metric::hairline);
    auto* text = new QLabel(label, holder);
    text->setObjectName(QStringLiteral("SettingLabel"));
    words->addWidget(text);
    if (!hint.isEmpty()) {
        auto* small = new QLabel(hint, holder);
        small->setObjectName(QStringLiteral("SettingHint"));
        small->setProperty("settingHint", true);  // kept if the name is changed
        small->setFont(uikit::font(FontRole::Status));
        small->setProperty("role", "secondary");
        small->setWordWrap(true);
        words->addWidget(small);
    }
    grid->addLayout(words, 0, 0, Qt::AlignVCenter);
    auto* right = new QWidget(holder);
    controls->setContentsMargins(0, 0, controls->property("rightInset").toInt(), 0);
    right->setLayout(controls);
    grid->addWidget(right, 0, 1, Qt::AlignRight | Qt::AlignVCenter);
    grid->setColumnStretch(0, 1);
    // One height for every row, the height of one with a one-line hint.
    const int even = 2 * metric::s8 + QFontMetrics(uikit::font(FontRole::Ui)).height() + metric::hairline +
                     QFontMetrics(uikit::font(FontRole::Status)).height();
    holder->setMinimumHeight(qMax(kFormRowMinHeight, even));
    holder->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    rows_->addWidget(holder);
    rowWidgets_.append(holder);
    return holder;
}

void FormGroup::fitLabels() {
    int width = qMax(kLabelWidth, minimumLabel_);
    for (QLabel* each : std::as_const(labels_)) width = qMax(width, each->sizeHint().width());
    for (QLabel* each : std::as_const(labels_)) each->setFixedWidth(width);
}

void FormGroup::setMinimumLabelWidth(int width) {
    minimumLabel_ = width;
    fitLabels();
}

int FormGroup::labelWidth() const { return labels_.isEmpty() ? kLabelWidth : labels_.first()->minimumWidth(); }

void FormGroup::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    // On a surface the cards stand out from the page, white on gray in light mode, as
    // System Settings has them; on a sheet they're a tint of the sheet.
    bool onSurface = false;
    for (QWidget* w = parentWidget(); w && !onSurface; w = w->parentWidget())
        if (auto* panel = qobject_cast<SlidePanel*>(w)) onSurface = panel->mode() == SlidePanel::Mode::Surface;
    p.setPen(QPen(color(Token::Separator), metric::hairline));
    p.setBrush(color(onSurface ? Token::GroupFill : Token::HoverTint));
    p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), metric::radiusPopover,
                      metric::radiusPopover);
    // Hairlines between rows, inset from the left where the labels start, as in System Settings.
    const int inset = rows_->contentsMargins().left();
    bool first = true;
    for (QWidget* row : std::as_const(rowWidgets_)) {
        if (row->isHidden()) continue;
        if (!first) p.fillRect(QRect(inset, row->y(), width() - inset, metric::hairline), color(Token::Separator));
        first = false;
    }
}

}  // namespace uikit
