#include "NativeFrame.h"

#include <QGuiApplication>
#include <QList>
#include <QVariant>
#include <QOperatingSystemVersion>
#include <QSettings>
#include <QWidget>
#include <QWindow>

#include "uikit/NativeWindow.h"
#include "uikit/Theme.h"

#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellapi.h>

// Attributes newer than some SDK headers.
#ifndef DWMWA_USE_IMMERSIVE_DARK_MODE
#define DWMWA_USE_IMMERSIVE_DARK_MODE 20
#endif
#ifndef DWMWA_WINDOW_CORNER_PREFERENCE
#define DWMWA_WINDOW_CORNER_PREFERENCE 33
#endif
#ifndef DWMWA_SYSTEMBACKDROP_TYPE
#define DWMWA_SYSTEMBACKDROP_TYPE 38
#endif
#ifndef DWMWA_BORDER_COLOR
#define DWMWA_BORDER_COLOR 34
#endif
#ifndef DWMWA_FORCE_ICONIC_REPRESENTATION
#define DWMWA_FORCE_ICONIC_REPRESENTATION 7
#endif
#ifndef DWMWA_DISALLOW_PEEK
#define DWMWA_DISALLOW_PEEK 11
#endif
#ifndef DWMWA_COLOR_NONE
#define DWMWA_COLOR_NONE 0xFFFFFFFE
#endif

namespace uikit {
namespace {

constexpr int kFirstBackdropBuild = 22621;  // Windows 11 22H2
constexpr DWORD kCornerRound = 2;           // DWMWCP_ROUND
constexpr DWORD kBackdropMica = 2;          // DWMSBT_MAINWINDOW
constexpr auto kPersonalizeKey =
    "HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize";

inline HWND asHwnd(void* h) { return reinterpret_cast<HWND>(h); }

// ROWAN_WINDOWS_BUILD stands in for the real build, so Windows 10's fallbacks can be
// checked on Windows 11 (19045 is 10's last).
int windowsBuild() {
    static const int build = [] {
        const int forced = qEnvironmentVariableIntValue("ROWAN_WINDOWS_BUILD");
        return forced > 0 ? forced : QOperatingSystemVersion::current().microVersion();
    }();
    return build;
}
constexpr int kFirstWindows11Build = 22000;

// Windows 11 keeps the system's resize frame on the left, right and bottom, outside
// the client, as its own windows have; it's invisible, so nothing in the window sits
// under it. Windows 10 would draw that frame and has no rounded corners, so there
// the client fills the window and the edges are hit-tested inside it, where a
// scrollbar takes over all but a thin strip of the band (see scrollBarEdge).
bool keepsNativeFrame() { return windowsBuild() >= kFirstWindows11Build; }

// Offscreen and minimal platforms hand out ids that aren't real windows.
bool nativeWindows() { return QGuiApplication::platformName() == QLatin1String("windows"); }

// Sized for the window's own monitor; plain GetSystemMetrics reports system DPI.
int resizeBorder(HWND hwnd) {
    const UINT dpi = ::GetDpiForWindow(hwnd);
    return ::GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) +
           ::GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi);
}

// Where the bands lie inside the client (Windows 10), a scrollbar at the edge keeps
// all but this outer strip, in 96 DPI pixels, so it can be grabbed and the edge resized.
constexpr int kScrollBarEdge = 2;
int scrollBarEdge(HWND hwnd) { return qMax(1, ::MulDiv(kScrollBarEdge, ::GetDpiForWindow(hwnd), 96)); }

}  // namespace

bool NativeFrame::supportsBackdrop() { return windowsBuild() >= kFirstBackdropBuild; }

bool NativeFrame::transparencyEnabled() {
    const QSettings personalize(QString::fromLatin1(kPersonalizeKey), QSettings::NativeFormat);
    return personalize.value(QStringLiteral("EnableTransparency"), 1).toInt() != 0;
}

NativeFrame::NativeFrame(QWidget* window) : QObject(window), window_(window) {}

NativeFrame::~NativeFrame() {
    if (filterInstalled_) qApp->removeNativeEventFilter(this);
}

void NativeFrame::attach() {
    if (!window_) return;
    HWND hwnd = reinterpret_cast<HWND>(window_->winId());
    hwnd_ = hwnd;

    // WS_THICKFRAME gives OS resize and Aero Snap; WS_MAXIMIZEBOX is required for
    // the snap-layout flyout. WM_NCCALCSIZE removes the visible frame again.
    LONG_PTR style = ::GetWindowLongPtrW(hwnd, GWL_STYLE);
    style |= WS_THICKFRAME | WS_CAPTION | WS_SYSMENU | WS_MAXIMIZEBOX | WS_MINIMIZEBOX;
    ::SetWindowLongPtrW(hwnd, GWL_STYLE, style);

    backdrop_ = supportsBackdrop();
    extendFrame();
    if (backdrop_) {
        const DWORD type = kBackdropMica;
        ::DwmSetWindowAttribute(hwnd, DWMWA_SYSTEMBACKDROP_TYPE, &type, sizeof(type));
    }
    if (windowsBuild() >= kFirstWindows11Build) {  // Windows 10 has neither attribute
        const DWORD corners = kCornerRound;
        ::DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, &corners, sizeof(corners));
        // Windows 11 rings every window with a half-transparent 1 px border, which reads
        // as an outline around the shadow. The shadow alone marks the edge, as on a Mac.
        const COLORREF border = DWMWA_COLOR_NONE;
        ::DwmSetWindowAttribute(hwnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    }

    if (!filterInstalled_) {
        qApp->installNativeEventFilter(this);
        filterInstalled_ = true;
    }

    ::SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                   SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    updateCorners();
}

void NativeFrame::setDarkMode(bool dark) {
    if (!hwnd_) return;
    const BOOL value = dark ? TRUE : FALSE;
    ::DwmSetWindowAttribute(asHwnd(hwnd_), DWMWA_USE_IMMERSIVE_DARK_MODE, &value, sizeof(value));
}

// Windows 11 rounds in DWM. Windows 10 has no such attribute, so clip with a region.
void NativeFrame::updateCorners() {
    if (!hwnd_ || windowsBuild() >= kFirstWindows11Build) return;
    HWND hwnd = asHwnd(hwnd_);
    if (::IsZoomed(hwnd)) {
        ::SetWindowRgn(hwnd, nullptr, TRUE);
        return;
    }
    RECT rc;
    ::GetWindowRect(hwnd, &rc);
    const int d = 2 * ::MulDiv(metric::radiusWindow, ::GetDpiForWindow(hwnd), 96);
    ::SetWindowRgn(hwnd, ::CreateRoundRectRgn(0, 0, rc.right - rc.left + 1, rc.bottom - rc.top + 1, d, d),
                   TRUE);
}

void NativeFrame::setSnapArea(const QRect& area) {
    snapArea_ = area;  // the same area may want new pixels after a DPI change
    extendFrame();
}

// Mica shows only where the frame reaches into the client. It's seen through the
// sidebar alone, at the left, so the frame stops at the max dot: over the frame,
// Windows offers snap layouts only above its own hidden maximize button, not the dot.
// Without a backdrop a 1 px sheet keeps the DWM shadow.
void NativeFrame::extendFrame() {
    if (!hwnd_ || !window_) return;
    QMargins extent(0, 0, 0, 1);
    if (backdrop_) {
        extent = snapArea_.isEmpty() ? QMargins(-1, -1, -1, -1)
                                     : QMargins(qMax(0, qFloor(snapArea_.left() * window_->devicePixelRatioF())), 0, 0, 0);
    }
    if (extent == extended_) return;
    extended_ = extent;
    const MARGINS sheet{extent.left(), extent.right(), extent.top(), extent.bottom()};
    ::DwmExtendFrameIntoClientArea(asHwnd(hwnd_), &sheet);
}

void NativeFrame::setMaxHovered(bool hovered) {
    if (maxHovered_ == hovered) return;
    maxHovered_ = hovered;
    emit maximizeButtonHoveredChanged();
}

void NativeFrame::setCloseHovered(bool hovered) {
    if (closeHovered_ == hovered) return;
    closeHovered_ = hovered;
    emit closeButtonHoveredChanged();
}

void NativeFrame::startKeyboard(Command command) {
    if (!hwnd_ || !nativeWindows()) return;
    // Posted, so the menu that asked has closed before the system's loop starts.
    ::PostMessageW(asHwnd(hwnd_), WM_SYSCOMMAND, command == Command::Move ? SC_MOVE : SC_SIZE, 0);
}

void NativeFrame::toggleMaximize() {
    HWND hwnd = asHwnd(hwnd_);
    ::ShowWindow(hwnd, ::IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
}

bool NativeFrame::nativeEventFilter(const QByteArray& eventType, void* message, qintptr* result) {
    if (eventType != QByteArrayLiteral("windows_generic_MSG")) return false;
    MSG* msg = static_cast<MSG*>(message);
    if (!hwnd_ || msg->hwnd != asHwnd(hwnd_)) return false;
    HWND hwnd = asHwnd(hwnd_);

    // Qt may pass a null result here.
    qintptr sink = 0;
    qintptr* res = result ? result : &sink;

    switch (msg->message) {
    // No caption: the client reaches the window's top. The rest of the frame stays
    // the system's where it can (see keepsNativeFrame).
    case WM_NCCALCSIZE: {
        if (msg->wParam == FALSE) return false;
        auto* params = reinterpret_cast<NCCALCSIZE_PARAMS*>(msg->lParam);
        RECT* rc = &params->rgrc[0];
        if (!::IsZoomed(hwnd) && keepsNativeFrame()) {
            const LONG top = rc->top;
            *res = ::DefWindowProcW(hwnd, WM_NCCALCSIZE, msg->wParam, msg->lParam);
            rc->top = top;
            return true;
        }
        // A maximized window overhangs the monitor by the frame thickness.
        if (::IsZoomed(hwnd)) {
            HMONITOR mon = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(MONITORINFO)};
            if (::GetMonitorInfoW(mon, &mi)) {
                *rc = mi.rcWork;
                // Leave a sliver so an auto-hide taskbar can still slide out.
                APPBARDATA abd{};
                abd.cbSize = sizeof(abd);
                if (::SHAppBarMessage(ABM_GETSTATE, &abd) & ABS_AUTOHIDE) {
                    const auto edgeHasBar = [&](UINT edge) {
                        APPBARDATA d{};
                        d.cbSize = sizeof(d);
                        d.uEdge = edge;
                        d.rc = mi.rcMonitor;
                        return ::SHAppBarMessage(ABM_GETAUTOHIDEBAREX, &d) != 0;
                    };
                    if (edgeHasBar(ABE_TOP)) rc->top += 1;
                    else if (edgeHasBar(ABE_BOTTOM)) rc->bottom -= 1;
                    else if (edgeHasBar(ABE_LEFT)) rc->left += 1;
                    else if (edgeHasBar(ABE_RIGHT)) rc->right -= 1;
                }
            }
        }
        *res = 0;
        return true;
    }

    // Maximize stays on the current monitor's work area.
    case WM_GETMINMAXINFO: {
        auto* mmi = reinterpret_cast<MINMAXINFO*>(msg->lParam);
        HMONITOR mon = ::MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(MONITORINFO)};
        if (::GetMonitorInfoW(mon, &mi)) {
            const RECT work = mi.rcWork, full = mi.rcMonitor;
            mmi->ptMaxPosition.x = work.left - full.left;
            mmi->ptMaxPosition.y = work.top - full.top;
            mmi->ptMaxSize.x = work.right - work.left;
            mmi->ptMaxSize.y = work.bottom - work.top;
        }
        if (window_) {
            // The minimum is the client's; the window adds whatever frame it keeps.
            RECT outer, inner;
            ::GetWindowRect(hwnd, &outer);
            ::GetClientRect(hwnd, &inner);
            const qreal dpr = window_->devicePixelRatioF();
            mmi->ptMinTrackSize.x = LONG(window_->minimumWidth() * dpr) + (outer.right - outer.left) - inner.right;
            mmi->ptMinTrackSize.y = LONG(window_->minimumHeight() * dpr) + (outer.bottom - outer.top) - inner.bottom;
        }
        *res = 0;
        return true;
    }

    case WM_NCHITTEST: {
        RECT rc;
        ::GetWindowRect(hwnd, &rc);
        const LONG x = GET_X_LPARAM(msg->lParam);
        const LONG y = GET_Y_LPARAM(msg->lParam);

        const qreal dpr = window_ ? window_->devicePixelRatioF() : 1.0;
        // From the client's corner, not the window's: maximized, the window overhangs
        // the screen by the frame, and measuring from its edge puts every point off by that.
        POINT client{x, y};
        ::ScreenToClient(hwnd, &client);
        const QPoint local(qFloor(client.x / dpr), qFloor(client.y / dpr));
        const Hit hit = hitTester_ ? hitTester_(local) : Hit::Client;

        if (!::IsZoomed(hwnd)) {
            // The system's resize border for this monitor's DPI, the same on every
            // edge. With the native frame kept, the left, right and bottom bands are
            // that frame, outside the client; only the top one lies over the title bar.
            const int border = resizeBorder(hwnd);
            const bool l = x < rc.left + border;
            const bool r = x >= rc.right - border;
            const bool t = y < rc.top + border;
            const bool b = y >= rc.bottom - border;
            if (t && l) { *res = HTTOPLEFT; return true; }
            if (t && r) { *res = HTTOPRIGHT; return true; }
            if (b && l) { *res = HTBOTTOMLEFT; return true; }
            if (b && r) { *res = HTBOTTOMRIGHT; return true; }
            // Inside the client, a scrollbar under an edge band wins all but its outer strip.
            if (hit == Hit::ScrollBar && !keepsNativeFrame()) {
                const int edge = scrollBarEdge(hwnd);
                if (x < rc.left + edge) { *res = HTLEFT; return true; }
                if (x >= rc.right - edge) { *res = HTRIGHT; return true; }
                if (y < rc.top + edge) { *res = HTTOP; return true; }
                if (y >= rc.bottom - edge) { *res = HTBOTTOM; return true; }
                *res = HTCLIENT;
                return true;
            }
            if (l) { *res = HTLEFT; return true; }
            if (r) { *res = HTRIGHT; return true; }
            if (t) { *res = HTTOP; return true; }
            if (b) { *res = HTBOTTOM; return true; }
        }

        switch (hit) {
        case Hit::MaximizeButton:
            *res = HTMAXBUTTON;
            break;
        case Hit::CloseButton:
            *res = HTCLOSE;
            break;
        case Hit::Caption:
            *res = HTCAPTION;
            break;
        case Hit::ScrollBar:
        case Hit::Client:
            *res = HTCLIENT;
            break;
        }
        return true;
    }

    // The max dot is a native caption button, so Qt can't see hovers on it; nor on
    // the close dot while it reaches a maximized window's corner.
    case WM_NCMOUSEMOVE:
        setMaxHovered(msg->wParam == HTMAXBUTTON);
        setCloseHovered(msg->wParam == HTCLOSE);
        return false;  // the OS shows the snap flyout from here
    case WM_NCMOUSELEAVE:
    case WM_MOUSEMOVE:
        setMaxHovered(false);
        setCloseHovered(false);
        return false;

    case WM_NCLBUTTONDOWN:
        if (msg->wParam == HTMAXBUTTON || msg->wParam == HTCLOSE) {
            *res = 0;
            return true;
        }
        return false;
    case WM_NCLBUTTONUP:
        if (msg->wParam == HTMAXBUTTON) {
            toggleMaximize();
            *res = 0;
            return true;
        }
        if (msg->wParam == HTCLOSE) {
            setCloseHovered(false);
            emit closeRequested();
            *res = 0;
            return true;
        }
        return false;

    // The native window menu is unstyled (Hard rule 8): Alt+Space and a right-click
    // on the caption open the window's own instead, and keyboard menu mode never starts.
    case WM_SYSKEYDOWN:
        if (msg->wParam == VK_SPACE) {
            emit windowMenuRequested({});
            *res = 0;
            return true;
        }
        return false;
    case WM_SYSCOMMAND:
        if ((msg->wParam & 0xFFF0) == SC_KEYMENU) {
            if (msg->lParam == VK_SPACE) emit windowMenuRequested({});
            *res = 0;
            return true;
        }
        return false;
    case WM_NCRBUTTONDOWN:
        if (msg->wParam == HTCAPTION) {
            *res = 0;
            return true;
        }
        return false;
    case WM_NCRBUTTONUP:
        if (msg->wParam == HTCAPTION) {
            const qreal ratio = window_ ? window_->devicePixelRatioF() : 1.0;
            POINT at{GET_X_LPARAM(msg->lParam), GET_Y_LPARAM(msg->lParam)};
            ::ScreenToClient(hwnd, &at);
            emit windowMenuRequested(window_ ? window_->mapToGlobal(QPoint(qFloor(at.x / ratio), qFloor(at.y / ratio)))
                                             : QPoint());
            *res = 0;
            return true;
        }
        return false;
    case WM_CONTEXTMENU:
        // Off the client, it would be the native menu; the client's own pass through.
        if (msg->lParam != -1 && ::SendMessageW(hwnd, WM_NCHITTEST, 0, msg->lParam) != HTCLIENT) {
            *res = 0;
            return true;
        }
        return false;

    case WM_SIZE:
        updateCorners();
        return false;

    // Windows sends this for personalization changes, transparency included.
    case WM_SETTINGCHANGE:
        if (msg->lParam && ::lstrcmpW(reinterpret_cast<LPCWSTR>(msg->lParam), L"ImmersiveColorSet") == 0)
            emit transparencyChanged();
        return false;

    default:
        return false;
    }
}

namespace nativewindow {

QMargins extendedFrame(const QWidget* window) {
    const auto* frame = window ? window->findChild<NativeFrame*>(Qt::FindDirectChildrenOnly) : nullptr;
    return frame ? frame->extendedFrame() : QMargins();
}

void setPreviewHidden(QWidget* window, bool hidden) {
    if (!window) return;
    window->setProperty("uikitPreviewHidden", hidden);
    if (!window->internalWinId() || !nativeWindows()) return;  // never shown: no picture of it yet
    HWND hwnd = reinterpret_cast<HWND>(window->internalWinId());
    const BOOL on = hidden ? TRUE : FALSE;
    ::DwmSetWindowAttribute(hwnd, DWMWA_FORCE_ICONIC_REPRESENTATION, &on, sizeof(on));
    ::DwmSetWindowAttribute(hwnd, DWMWA_DISALLOW_PEEK, &on, sizeof(on));
    window->setProperty("uikitPreviewWindow", quintptr(hwnd));  // which native window it was set on
    // Whatever DWM kept from before, minimized or not, is dropped.
    ::DwmInvalidateIconicBitmaps(hwnd);
}

bool isPreviewHidden(const QWidget* window) { return window && window->property("uikitPreviewHidden").toBool(); }

int dismissNativeDialogs() {
    if (!nativeWindows()) return 0;
    struct Found {
        DWORD pid;
        QList<HWND> dialogs;
    } found{::GetCurrentProcessId(), {}};
    ::EnumWindows(
        [](HWND hwnd, LPARAM param) -> BOOL {
            auto* f = reinterpret_cast<Found*>(param);
            DWORD pid = 0;
            ::GetWindowThreadProcessId(hwnd, &pid);
            wchar_t name[16] = {};
            // #32770 is the system dialog class: the file picker and its message boxes.
            // Qt's own windows have classes of their own.
            if (pid == f->pid && ::IsWindowVisible(hwnd) && ::GetClassNameW(hwnd, name, 16) &&
                ::lstrcmpW(name, L"#32770") == 0)
                f->dialogs.append(hwnd);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&found));
    // As if Cancel were pressed: the dialog returns with nothing chosen.
    for (HWND dialog : std::as_const(found.dialogs)) ::PostMessageW(dialog, WM_COMMAND, IDCANCEL, 0);
    return int(found.dialogs.size());
}

}  // namespace nativewindow

}  // namespace uikit
