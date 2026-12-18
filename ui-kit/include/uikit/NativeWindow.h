#pragma once

#include <QMargins>

class QWidget;

namespace uikit::nativewindow {

// Shows the app icon instead of the window in the taskbar thumbnail, Alt+Tab and
// Peek, so a locked window's contents never show there, even from the picture
// Windows kept while it was minimized. Off again, the live preview is back.
void setPreviewHidden(QWidget* window, bool hidden);
bool isPreviewHidden(const QWidget* window);

// How far the frame reaches into the client, in its pixels, -1 on every side for all
// of it. The window's Mica shows only there.
QMargins extendedFrame(const QWidget* window);

// Cancels the native dialogs this app has open, like the file picker; they aren't
// Qt windows, so nothing else can cover them. Returns how many were asked to close.
int dismissNativeDialogs();

}  // namespace uikit::nativewindow
