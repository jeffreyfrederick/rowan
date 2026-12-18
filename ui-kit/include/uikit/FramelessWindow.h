#pragma once

#include <QWidget>

class QHBoxLayout;
class QMenu;

namespace uikit {

class NativeFrame;
class Sidebar;
class StatusBar;
class TitleBar;

// The application shell: title bar, optional sidebar, content and status bar.
class FramelessWindow : public QWidget {
    Q_OBJECT
public:
    explicit FramelessWindow(QWidget* parent = nullptr);

    TitleBar* titleBar() const { return titleBar_; }
    StatusBar* statusBar() const { return statusBar_; }
    // Where overlays start: under the title bar, whatever its height (52, or 40 with no toolbar).
    int titleBarBottom() const;
    Sidebar* sidebar();

    void setContent(QWidget* widget);
    // A narrow strip at the far left, before the sidebar, like a list of open documents.
    void setRail(QWidget* widget);
    // Restore, Minimize, Maximize and Close, as Alt+Space or a right-click on the
    // title bar opens it. A null position puts it under the title bar's left end.
    void showWindowMenu(const QPoint& globalPos = {});
    QMenu* windowMenu() const { return windowMenu_; }
    // The least the content can take, such as split panes that each keep room to
    // work in: the window's minimum grows to it, and never drops below its own.
    void setContentMinimum(const QSize& size);
    // The native window the frame handling is on; it follows a new one Qt makes.
    WId framedWindow() const { return framed_; }

protected:
    bool event(QEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;

private:
    void toggleMaximized();
    void updateSidebarBackdrop();
    void updateSnapArea();

    NativeFrame* frame_;
    TitleBar* titleBar_;
    StatusBar* statusBar_;
    QHBoxLayout* body_;
    Sidebar* sidebar_ = nullptr;
    QWidget* rail_ = nullptr;
    QWidget* content_ = nullptr;
    QMenu* windowMenu_ = nullptr;
    bool altArmed_ = false;
    bool attached_ = false;
    WId framed_ = 0;
    void attachFrame();
};

}  // namespace uikit
