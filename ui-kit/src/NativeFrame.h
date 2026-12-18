#pragma once

#include <QAbstractNativeEventFilter>
#include <QMargins>
#include <QObject>
#include <QPoint>
#include <QPointer>
#include <QRect>

#include <functional>

class QWidget;

namespace uikit {

// Takes over the non-client area so Windows drives move, resize, maximize, Aero
// Snap and the Win11 snap-layout flyout. Everything the tester doesn't claim
// stays client area and keeps receiving normal mouse events.
class NativeFrame : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
public:
    enum class Hit { Client, Caption, MaximizeButton, CloseButton, ScrollBar };
    using HitTester = std::function<Hit(const QPoint& windowPos)>;

    explicit NativeFrame(QWidget* window);
    ~NativeFrame() override;

    void attach();
    // The window menu's Move and Size: the system's keyboard move or resize, arrows then Enter.
    enum class Command { Move, Size };
    void startKeyboard(Command command);
    void setHitTester(HitTester tester) { hitTester_ = std::move(tester); }
    // Where the maximize dot is, in window coordinates. Over the extended frame Windows
    // offers snap layouts only where its own maximize button would be, so Mica, which
    // needs that frame, stops short of the dot.
    void setSnapArea(const QRect& area);
    // The frame extended into the client, in its pixels; -1 on every side for all of it.
    QMargins extendedFrame() const { return extended_; }
    void setDarkMode(bool dark);
    bool backdropActive() const { return backdrop_; }
    bool maximizeButtonHovered() const { return maxHovered_; }
    bool closeButtonHovered() const { return closeHovered_; }

    bool nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) override;

    // True when the OS can draw Mica behind the window.
    static bool supportsBackdrop();
    // The user's "Transparency effects" setting. Off, Windows paints Mica flat.
    static bool transparencyEnabled();

signals:
    void maximizeButtonHoveredChanged();
    void closeButtonHoveredChanged();
    // Maximized, the close dot reaches the screen corner, where Windows answers it.
    void closeRequested();
    void transparencyChanged();
    // Alt+Space or a right-click on the caption: the window menu, at globalPos. The
    // native one would show unstyled, so the window draws its own.
    void windowMenuRequested(const QPoint& globalPos);

private:
    void setMaxHovered(bool hovered);
    void setCloseHovered(bool hovered);
    void toggleMaximize();
    void updateCorners();
    void extendFrame();

    QPointer<QWidget> window_;
    void* hwnd_ = nullptr;  // HWND, opaque to keep windows.h out of the header
    bool filterInstalled_ = false;
    bool backdrop_ = false;
    bool maxHovered_ = false;
    bool closeHovered_ = false;
    QRect snapArea_;
    QMargins extended_;
    HitTester hitTester_;
};

}  // namespace uikit
