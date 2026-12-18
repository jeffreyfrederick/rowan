#include "uikit/FramelessWindow.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMenu>
#include <QPainter>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include "NativeFrame.h"
#include "uikit/NativeWindow.h"
#include "uikit/Sidebar.h"
#include "uikit/SlidePanel.h"
#include "uikit/StatusBar.h"
#include "uikit/Theme.h"
#include "uikit/TitleBar.h"
#include "uikit/WindowDots.h"

namespace uikit {
namespace {

constexpr QSize kMinimumSize(900, 460);

}  // namespace

void FramelessWindow::setContentMinimum(const QSize& size) {
    const QSize wanted = kMinimumSize.expandedTo(size);
    if (minimumSize() != wanted) setMinimumSize(wanted);
}

int FramelessWindow::titleBarBottom() const { return titleBar_->geometry().bottom() + 1; }

FramelessWindow::FramelessWindow(QWidget* parent)
    : QWidget(parent, Qt::Window),
      frame_(new NativeFrame(this)),
      titleBar_(new TitleBar(this)),
      statusBar_(new StatusBar(this)),
      body_(new QHBoxLayout) {
    setMinimumSize(kMinimumSize);
    setFocusPolicy(Qt::ClickFocus);

    // No FramelessWindowHint here: it makes translucent raster windows layered,
    // and DWM won't draw Mica behind a layered window.
    if (NativeFrame::supportsBackdrop()) setAttribute(Qt::WA_TranslucentBackground);

    body_->setContentsMargins(0, 0, 0, 0);
    body_->setSpacing(0);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);
    root->addWidget(titleBar_);
    root->addLayout(body_, 1);
    root->addWidget(statusBar_);

    frame_->setHitTester([this](const QPoint& pos) {
        WindowDots* dots = titleBar_->dots();
        const QPoint local = titleBar_->mapFrom(this, pos);
        if (dots->maximizeRect().contains(dots->mapFrom(this, pos)))
            return NativeFrame::Hit::MaximizeButton;
        // Maximized, the close dot owns the screen's top-right corner: everything from
        // its left edge to the right edge, from its bottom up to the top.
        if (isMaximized() && dots->isVisible()) {
            const QRect close(dots->mapTo(this, dots->closeRect().topLeft()), dots->closeRect().size());
            if (pos.x() >= close.left() && pos.y() <= close.bottom()) return NativeFrame::Hit::CloseButton;
        }
        if (titleBar_->isCaption(local)) return NativeFrame::Hit::Caption;
        return qobject_cast<QScrollBar*>(childAt(pos)) ? NativeFrame::Hit::ScrollBar : NativeFrame::Hit::Client;
    });
    connect(frame_, &NativeFrame::maximizeButtonHoveredChanged, this, [this] {
        titleBar_->dots()->setMaximizeHovered(frame_->maximizeButtonHovered());
    });
    connect(frame_, &NativeFrame::closeButtonHoveredChanged, this,
            [this] { titleBar_->dots()->setCloseHovered(frame_->closeButtonHovered()); });
    connect(frame_, &NativeFrame::closeRequested, this, &QWidget::close);

    connect(frame_, &NativeFrame::windowMenuRequested, this, &FramelessWindow::showWindowMenu);
    connect(frame_, &NativeFrame::transparencyChanged, this, &FramelessWindow::updateSidebarBackdrop);
    connect(&Theme::instance(), &Theme::sidebarEffectChanged, this,
            &FramelessWindow::updateSidebarBackdrop);

    WindowDots* dots = titleBar_->dots();
    connect(dots, &WindowDots::closeRequested, this, &QWidget::close);
    connect(dots, &WindowDots::minimizeRequested, this, &QWidget::showMinimized);
    connect(dots, &WindowDots::maximizeRequested, this, &FramelessWindow::toggleMaximized);

    connect(&Theme::instance(), &Theme::changed, this, [this] {
        frame_->setDarkMode(Theme::instance().isDark());
        update();
    });
    qApp->installEventFilter(this);
}

Sidebar* FramelessWindow::sidebar() {
    if (!sidebar_) {
        sidebar_ = new Sidebar(this);
        updateSidebarBackdrop();
        body_->insertWidget(rail_ ? 1 : 0, sidebar_);
    }
    return sidebar_;
}

void FramelessWindow::updateSidebarBackdrop() {
    if (!sidebar_) return;
    sidebar_->setTranslucent(NativeFrame::supportsBackdrop() && NativeFrame::transparencyEnabled() &&
                              Theme::instance().sidebarTranslucent());
}

void FramelessWindow::setRail(QWidget* widget) {
    if (rail_) {
        body_->removeWidget(rail_);
        rail_->deleteLater();
    }
    rail_ = widget;
    body_->insertWidget(0, widget);
}

void FramelessWindow::setContent(QWidget* widget) {
    if (content_) {
        body_->removeWidget(content_);
        content_->deleteLater();
    }
    content_ = widget;
    body_->addWidget(widget, 1);
}

void FramelessWindow::toggleMaximized() { isMaximized() ? showNormal() : showMaximized(); }

void FramelessWindow::showWindowMenu(const QPoint& globalPos) {
    // Alt+Space: the frame takes the Space, so the Alt let go after it isn't a lone Alt.
    altArmed_ = false;
    if (!windowMenu_) {
        windowMenu_ = new QMenu(this);
        windowMenu_->setObjectName(QStringLiteral("WindowMenu"));
        // The system menu's access keys: Alt+Space, then R, M, S, N, X or C.
        windowMenu_->addAction(tr("&Restore"), this, &QWidget::showNormal)->setObjectName(QStringLiteral("WindowRestore"));
        // Move and Size hand over to the system's keyboard loop: arrows, then Enter or Esc.
        windowMenu_->addAction(tr("&Move"), this, [this] { frame_->startKeyboard(NativeFrame::Command::Move); })
            ->setObjectName(QStringLiteral("WindowMove"));
        windowMenu_->addAction(tr("&Size"), this, [this] { frame_->startKeyboard(NativeFrame::Command::Size); })
            ->setObjectName(QStringLiteral("WindowSize"));
        windowMenu_->addAction(tr("Mi&nimize"), this, &QWidget::showMinimized)->setObjectName(QStringLiteral("WindowMinimize"));
        windowMenu_->addAction(tr("Ma&ximize"), this, &QWidget::showMaximized)->setObjectName(QStringLiteral("WindowMaximize"));
        windowMenu_->addSeparator();
        QAction* close = windowMenu_->addAction(tr("&Close"), this, &QWidget::close);
        close->setObjectName(QStringLiteral("WindowClose"));
        close->setShortcut(QKeySequence(Qt::ALT | Qt::Key_F4));  // shown only; Windows handles the key
        close->setShortcutContext(Qt::WidgetShortcut);
    }
    const bool full = isMaximized() || isFullScreen();
    for (QAction* a : windowMenu_->actions()) {
        if (a->objectName() == u"WindowRestore") a->setEnabled(full);
        if (a->objectName() == u"WindowMaximize" || a->objectName() == u"WindowMove" || a->objectName() == u"WindowSize")
            a->setEnabled(!full);
    }
    const QPoint at = globalPos.isNull() ? mapToGlobal(QPoint(metric::s8, titleBar_->height())) : globalPos;
    windowMenu_->popup(at);
}

void FramelessWindow::updateSnapArea() {
    WindowDots* dots = titleBar_->dots();
    const QRect dot = dots->maximizeRect();
    frame_->setSnapArea(dots->isHidden() ? QRect() : QRect(dots->mapTo(this, dot.topLeft()), dot.size()));
}

void FramelessWindow::showEvent(QShowEvent* event) {
    if (!attached_) {
        attached_ = true;
        attachFrame();
        // Start with nothing focused so no control opens wearing a focus ring.
        setFocus();
    } else if (framed_ != winId()) {
        attachFrame();  // a new native window since: it'd show the system's frame
    }
    QWidget::showEvent(event);
}

// Qt can give the window a new native handle (a screen change, a hide and a re-create).
// The frame handling must move to it, or Windows draws its own title bar and buttons.
bool FramelessWindow::event(QEvent* event) {
    if (event->type() == QEvent::WinIdChange && attached_ && isVisible())
        QTimer::singleShot(0, this, [this] {
            if (isVisible() && framed_ != winId()) attachFrame();
        });
    return QWidget::event(event);
}

void FramelessWindow::attachFrame() {
    framed_ = winId();
    updateSnapArea();
    frame_->attach();
    frame_->setDarkMode(Theme::instance().isDark());
    // A locked window's preview stays hidden on the new native window too.
    if (nativewindow::isPreviewHidden(this)) nativewindow::setPreviewHidden(this, true);
}

// Only the sidebar is see-through; the rest is opaque content.
void FramelessWindow::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(rect(), color(Token::BgWindow));
}

// A lone Alt press and release opens the app menu.
bool FramelessWindow::eventFilter(QObject* watched, QEvent* event) {
    // Mica stops short of the max dot, wherever the title bar puts it, in this screen's pixels.
    const QEvent::Type type = event->type();
    if ((watched == titleBar_->dots() &&
         (type == QEvent::Move || type == QEvent::Resize || type == QEvent::Show || type == QEvent::Hide)) ||
        (watched == this && type == QEvent::DevicePixelRatioChange))
        updateSnapArea();
    if (event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        altArmed_ = key->key() == Qt::Key_Alt && !key->isAutoRepeat();
    } else if (event->type() == QEvent::KeyRelease) {
        const auto* key = static_cast<QKeyEvent*>(event);
        // Not over a sheet: its menus would open other sheets on top.
        if (key->key() == Qt::Key_Alt && altArmed_ && isActiveWindow() && !SlidePanel::topOpen(this))
            titleBar_->showAppMenu();
        if (key->key() == Qt::Key_Alt) altArmed_ = false;
    } else if (event->type() == QEvent::ShortcutOverride) {
        // A shortcut can take the key before it's a key press: Alt+Enter isn't a lone Alt.
        if (static_cast<QKeyEvent*>(event)->key() != Qt::Key_Alt) altArmed_ = false;
    } else if (event->type() == QEvent::Shortcut || event->type() == QEvent::MouseButtonPress) {
        altArmed_ = false;
    }
    return QWidget::eventFilter(watched, event);
}

}  // namespace uikit
