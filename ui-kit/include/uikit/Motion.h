#pragma once

#include <functional>

class QWidget;

namespace uikit {

// Windows' "Show animations in Windows" (Accessibility > Visual effects). Off, panels
// and popovers appear and go at once.
bool motionEnabled();
// Tests pin it either way; -1 follows the system again.
void setMotionOverride(int enabled);
// A duration, or 0 when motion is off.
int motionMs(int ms);

// A popover's entrance: a fade with a 4 px drop from its anchor, over 180 ms,
// OutCubic. Its exit runs the same way back with InCubic and hides it at the
// end; it takes no clicks on the way out. Both cut straight to the end when
// motion is off. Safe to call again mid-way.
void popIn(QWidget* popover);
void popOut(QWidget* popover);
bool isPopping(const QWidget* popover);

// Opens or closes a side panel or a console by easing its size between 0 and
// full over 220 ms: OutCubic opening, InCubic closing. apply sets the size each
// frame. The panel shows before it opens and hides once it's closed; done runs
// at the end, or at once when motion is off. Again mid-way, it turns back from
// where it is.
void slidePanel(QWidget* panel, bool open, int full, const std::function<void(int)>& apply,
                const std::function<void()>& done = {});
bool isSliding(const QWidget* panel);
// Where it's headed: open, or closed, whether it's moving or not.
bool isSlidingOpen(const QWidget* panel);

}  // namespace uikit
