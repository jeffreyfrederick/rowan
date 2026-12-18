#include "NativeFrame.h"

#include <QVariant>
#include <QWidget>

#include "uikit/NativeWindow.h"

// The Mac frame lands with the Mac port.
namespace uikit {

NativeFrame::NativeFrame(QWidget* window) : QObject(nullptr), window_(window) {}
NativeFrame::~NativeFrame() = default;
void NativeFrame::attach() {}
void NativeFrame::startKeyboard(Command) {}
void NativeFrame::setDarkMode(bool) {}
void NativeFrame::setMaxHovered(bool) {}
void NativeFrame::setCloseHovered(bool) {}
void NativeFrame::toggleMaximize() {}
void NativeFrame::updateCorners() {}
void NativeFrame::setSnapArea(const QRect& area) { snapArea_ = area; }
void NativeFrame::extendFrame() {}
bool NativeFrame::nativeEventFilter(const QByteArray&, void*, qintptr*) { return false; }
bool NativeFrame::supportsBackdrop() { return false; }
bool NativeFrame::transparencyEnabled() { return false; }

namespace nativewindow {
QMargins extendedFrame(const QWidget*) { return {}; }
void setPreviewHidden(QWidget* window, bool hidden) {
    if (window) window->setProperty("uikitPreviewHidden", hidden);
}
bool isPreviewHidden(const QWidget* window) { return window && window->property("uikitPreviewHidden").toBool(); }
int dismissNativeDialogs() { return 0; }
}  // namespace nativewindow

}  // namespace uikit
