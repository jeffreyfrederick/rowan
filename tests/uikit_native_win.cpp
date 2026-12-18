// The frame on a real window, apart from uikit_tests.cpp since windows.h's macros
// clash with names there. Run from uikit_tests on Windows' own platform.
#include <QApplication>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QOperatingSystemVersion>
#include <QScrollBar>
#include <QtMath>
#include <QWidget>
#include <QWindow>

#include <cstdio>
#include <string>

#include "uikit/FramelessWindow.h"
#include "uikit/NativeWindow.h"
#include "uikit/TitleBar.h"
#include "uikit/WindowDots.h"

#include <windows.h>

using namespace uikit;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    ++failures;
    std::fprintf(stderr, "FAILED: %s\n", what);
}

// A real window, not offscreen: the frame Windows keeps, its hit tests, maximize,
// and the native dialogs a lock cancels. It's see-through, so nothing shows on screen.
INT_PTR CALLBACK cancelsItself(HWND dialog, UINT message, WPARAM wParam, LPARAM) {
    if (message == WM_COMMAND && LOWORD(wParam) == IDCANCEL) {
        DestroyWindow(dialog);
        return TRUE;
    }
    return message == WM_INITDIALOG;
}

}  // namespace

int testNativeFrame() {
    FramelessWindow window;
    auto* content = new QWidget;
    auto* row = new QHBoxLayout(content);
    row->setContentsMargins(0, 0, 0, 0);
    row->addStretch(1);
    auto* bar = new QScrollBar(Qt::Vertical, content);
    bar->setRange(0, 100);
    row->addWidget(bar);
    window.setContent(content);
    window.setWindowOpacity(0.0);
    window.setAttribute(Qt::WA_ShowWithoutActivating);
    window.resize(1000, 640);
    window.show();
    QApplication::processEvents();
    HWND hwnd = reinterpret_cast<HWND>(window.winId());
    const qreal dpr = window.devicePixelRatioF();
    const UINT dpi = GetDpiForWindow(hwnd);
    const int frame = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
    const auto rects = [&](RECT* outer, RECT* inner) {
        GetWindowRect(hwnd, outer);
        GetClientRect(hwnd, inner);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(inner), 2);
    };
    RECT outer, inner;
    rects(&outer, &inner);
    // ROWAN_WINDOWS_BUILD=19045 runs Windows 10's frame here, as NativeFrame_win.cpp reads it.
    const int forced = qEnvironmentVariableIntValue("ROWAN_WINDOWS_BUILD");
    const bool win11 = forced > 0 ? forced >= 22000 : QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11;
    std::fprintf(stderr, "  native frame: as Windows %s%s\n", win11 ? "11" : "10", forced > 0 ? " (forced)" : "");
    std::fprintf(stderr, "  native frame: window %ld,%ld %ldx%ld, client %ld,%ld %ldx%ld, frame %d, dpr %.2f\n", outer.left,
                 outer.top, outer.right - outer.left, outer.bottom - outer.top, inner.left, inner.top,
                 inner.right - inner.left, inner.bottom - inner.top, frame, dpr);
    check(qAbs((inner.right - inner.left) - qRound(window.width() * dpr)) <= 1 &&
              qAbs((inner.bottom - inner.top) - qRound(window.height() * dpr)) <= 1,
          "native frame: Qt's size is the client's");
    if (win11)
        check(inner.top == outer.top && inner.left - outer.left == frame && outer.right - inner.right == frame &&
                  outer.bottom - inner.bottom == frame,
              "native frame: the resize frame sits outside the client, left, right and bottom; none on top");
    else
        check(inner.left == outer.left && inner.top == outer.top && inner.right == outer.right && inner.bottom == outer.bottom,
              "native frame: Windows 10, the client fills the window");
    const QPoint origin = window.mapToGlobal(QPoint(0, 0));
    std::fprintf(stderr, "  native frame: Qt puts the client at %d,%d\n", origin.x(), origin.y());

    const auto hit = [&](LONG x, LONG y) { return LRESULT(SendMessageW(hwnd, WM_NCHITTEST, 0, MAKELPARAM(x, y))); };
    const LONG midY = (inner.top + inner.bottom) / 2, midX = (inner.left + inner.right) / 2;
    check(hit(outer.left + 1, midY) == HTLEFT && hit(outer.right - 2, midY) == HTRIGHT && hit(midX, outer.bottom - 2) == HTBOTTOM &&
              hit(midX, outer.top + 1) == HTTOP && hit(outer.right - 2, outer.bottom - 2) == HTBOTTOMRIGHT,
          "native frame: the edges resize");
    // The right-edge scrollbar is all client, so it can be grabbed.
    const QRect barAt(bar->mapTo(&window, QPoint(0, 0)), bar->size());
    const LONG barX = inner.left + LONG(qFloor(barAt.right() * dpr));
    const LONG barY = inner.top + LONG(qFloor(barAt.center().y() * dpr));
    if (win11)
        check(barAt.right() == window.width() - 1 && hit(barX, barY) == HTCLIENT && hit(barX - LONG(4 * dpr), barY) == HTCLIENT,
              "native frame: a scrollbar on the right edge isn't under the resize band");
    // On Windows 10 the band is inside the client. The scrollbar wins all of it
    // but a thin outer strip; beside anything else the band keeps its full width.
    else
        check(barAt.right() == window.width() - 1 && hit(outer.right - 1, barY) == HTRIGHT &&
                  hit(barX - LONG(4 * dpr), barY) == HTCLIENT && hit(outer.right - frame + 1, inner.top + LONG(30 * dpr)) == HTRIGHT,
              "native frame: Windows 10, a scrollbar on the right edge keeps all but a thin resize strip");
    WindowDots* dots = window.titleBar()->dots();
    const QPoint dot = dots->mapTo(&window, dots->maximizeRect().center());
    check(hit(inner.left + LONG(dot.x() * dpr), inner.top + LONG(dot.y() * dpr)) == HTMAXBUTTON,
          "native frame: the maximize dot is the maximize button, for snap layouts");
    // Over the extended frame Windows shows snap layouts only above its own hidden
    // maximize button, so Mica's frame stops short of the dot.
    const int build = forced > 0 ? forced : QOperatingSystemVersion::current().microVersion();
    const bool mica = build >= 22621;
    const auto frameStopsAtDot = [&] {
        const QMargins glass = nativewindow::extendedFrame(&window);
        const int dotLeft = qFloor(dots->mapTo(&window, dots->maximizeRect().topLeft()).x() * dpr);
        std::fprintf(stderr, "  native frame: extended %d,%d,%d,%d, max dot from %d\n", glass.left(), glass.top(),
                     glass.right(), glass.bottom(), dotLeft);
        return mica ? glass.left() > dotLeft / 2 && glass.left() <= dotLeft && glass.top() == 0 && glass.right() == 0 &&
                          glass.bottom() == 0
                    : glass == QMargins(0, 0, 0, 1);
    };
    check(frameStopsAtDot(), mica ? "native frame: Mica's frame reaches the max dot and no further"
                                  : "native frame: no Mica, a 1 px frame keeps the shadow");

    // Never smaller than the minimum, frame and all.
    SetWindowPos(hwnd, nullptr, 0, 0, 200, 200, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    QApplication::processEvents();
    rects(&outer, &inner);
    check(inner.right - inner.left >= qFloor(window.minimumWidth() * dpr) &&
              inner.bottom - inner.top >= qFloor(window.minimumHeight() * dpr) && window.width() >= window.minimumWidth(),
          "native frame: the client keeps its minimum size");
    window.resize(1000, 640);
    QApplication::processEvents();

    // Maximized: exactly the work area, nothing past it.
    window.showMaximized();
    QApplication::processEvents();
    rects(&outer, &inner);
    MONITORINFO mi{sizeof(MONITORINFO)};
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
    std::fprintf(stderr, "  maximized: client %ld,%ld-%ld,%ld, work %ld,%ld-%ld,%ld\n", inner.left, inner.top, inner.right,
                 inner.bottom, mi.rcWork.left, mi.rcWork.top, mi.rcWork.right, mi.rcWork.bottom);
    check(inner.left >= mi.rcWork.left && inner.top >= mi.rcWork.top && inner.right <= mi.rcWork.right &&
              inner.bottom <= mi.rcWork.bottom && inner.right - inner.left >= mi.rcWork.right - mi.rcWork.left - 1 &&
              inner.bottom - inner.top >= mi.rcWork.bottom - mi.rcWork.top - 1,
          "native frame: maximized fills the work area and no more");
    check(qAbs((inner.right - inner.left) - qRound(window.width() * dpr)) <= 1, "native frame: maximized, Qt's size is the client's");
    const QPoint maxDot = dots->mapTo(&window, dots->maximizeRect().center());
    check(hit(inner.left + LONG(maxDot.x() * dpr), inner.top + LONG(maxDot.y() * dpr)) == HTMAXBUTTON &&
              hit(inner.right - 1, (inner.top + inner.bottom) / 2) == HTCLIENT,
          "native frame: maximized, the dot still snaps and the edge is client");
    check(frameStopsAtDot(), "native frame: maximized, the frame follows the dot");
    // Maximized, the screen's top-right corner closes, and so do the top and
    // right edges beside the close dot.
    const QRect closeAt(dots->mapTo(&window, dots->closeRect().topLeft()), dots->closeRect().size());
    const LONG closeX = inner.left + LONG(closeAt.center().x() * dpr), closeY = inner.top + LONG(closeAt.center().y() * dpr);
    check(hit(inner.right - 1, inner.top) == HTCLOSE && hit(closeX, inner.top) == HTCLOSE &&
              hit(inner.right - 1, closeY) == HTCLOSE && hit(closeX, closeY) == HTCLOSE,
          "native frame: maximized, the close dot owns the corner and the edges beside it");
    check(hit(inner.left + LONG((closeAt.left() - 2) * dpr), inner.top) != HTCLOSE &&
              hit(inner.right - 1, inner.top + LONG((closeAt.bottom() + 2) * dpr)) != HTCLOSE,
          "native frame: maximized, and no further");
    window.showNormal();
    QApplication::processEvents();
    rects(&outer, &inner);
    if (win11) check(inner.left - outer.left == frame && outer.right - inner.right == frame, "native frame: restored, the frame is back");
    const QRect closeNormal(dots->mapTo(&window, dots->closeRect().topLeft()), dots->closeRect().size());
    check(hit(inner.left + LONG(closeNormal.center().x() * dpr), inner.top + LONG(closeNormal.center().y() * dpr)) == HTCLIENT &&
              hit(outer.right - 2, outer.top + 1) == HTTOPRIGHT,
          "native frame: restored, the close dot is the window's own and the corner resizes");

    // A locked window's preview is the icon.
    nativewindow::setPreviewHidden(&window, true);
    check(nativewindow::isPreviewHidden(&window), "native window: preview hidden");
    nativewindow::setPreviewHidden(&window, false);
    check(!nativewindow::isPreviewHidden(&window), "native window: and shown");

    // A new native window, made while hidden or while showing, gets the
    // frame itself again, and a locked window's hidden preview with it.
    nativewindow::setPreviewHidden(&window, true);
    for (const bool showing : {false, true}) {
        const WId before = window.winId();
        if (showing) {
            window.windowHandle()->destroy();
            window.windowHandle()->create();  // as a screen change does it, with no show event
            window.windowHandle()->setVisible(true);
        } else {
            window.hide();
            window.windowHandle()->destroy();
            window.show();
        }
        QElapsedTimer waited;
        waited.start();
        while (window.framedWindow() != window.winId() && waited.elapsed() < 2000) QApplication::processEvents();
        QApplication::processEvents();
        hwnd = reinterpret_cast<HWND>(window.winId());
        rects(&outer, &inner);
        const std::string how = showing ? "made while showing" : "made while hidden";
        check(window.winId() != before && inner.top == outer.top &&
                  qAbs((inner.bottom - inner.top) - qRound(window.height() * dpr)) <= 1,
              ("native frame: a new native window " + how + " has no system title bar").c_str());
        check(window.property("uikitPreviewWindow").value<quintptr>() == quintptr(hwnd),
              ("native window: the preview stays hidden on a new native window " + how).c_str());
    }
    nativewindow::setPreviewHidden(&window, false);

    // A system dialog this app has open is cancelled.
    struct Template {
        DLGTEMPLATE head;
        WORD menu = 0, cls = 0, title = 0;
    } tpl{};
    tpl.head.style = WS_POPUP;
    tpl.head.dwExtendedStyle = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    tpl.head.cx = 50;
    tpl.head.cy = 20;
    HWND dialog = CreateDialogIndirectParamW(GetModuleHandleW(nullptr), &tpl.head, nullptr, cancelsItself, 0);
    SetWindowPos(dialog, nullptr, -32000, -32000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    check(dialog && IsWindowVisible(dialog), "native dialog: one open");
    check(nativewindow::dismissNativeDialogs() == 1, "native dialog: found, and only it");
    QElapsedTimer waited;
    waited.start();
    while (IsWindow(dialog) && waited.elapsed() < 3000) QApplication::processEvents();
    check(!IsWindow(dialog), "native dialog: cancelled");
    if (IsWindow(dialog)) DestroyWindow(dialog);

    // A click in the maximized corner closes the window.
    window.showMaximized();
    QApplication::processEvents();
    rects(&outer, &inner);
    const LPARAM corner = MAKELPARAM(inner.right - 1, inner.top);
    // Posted like real input: Qt's filters see mouse messages as they leave the queue.
    PostMessageW(hwnd, WM_NCLBUTTONDOWN, HTCLOSE, corner);
    PostMessageW(hwnd, WM_NCLBUTTONUP, HTCLOSE, corner);
    QElapsedTimer clicked;
    clicked.start();
    while (window.isVisible() && clicked.elapsed() < 3000) QApplication::processEvents();
    check(!window.isVisible(), "native frame: maximized, a click in the corner closes");
    window.close();
    return failures;
}
