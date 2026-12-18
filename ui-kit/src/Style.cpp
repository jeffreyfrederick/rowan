#include "uikit/Style.h"

#include <QAbstractItemView>
#include <QApplication>
#include <QFocusEvent>
#include <QItemSelectionModel>
#include <QKeySequence>
#include <QListView>
#include <QTableView>
#include <QAbstractSpinBox>
#include <QComboBox>
#include <QEvent>
#include <QFormLayout>
#include <QLabel>
#include <QLayout>
#include <QLinearGradient>
#include <QLineEdit>
#include <QMenu>
#include <QPainter>
#include <QPainterPath>
#include <QRegularExpression>
#include <QPushButton>
#include <QAbstractScrollArea>
#include <QScrollBar>
#include <QStyleFactory>
#include <QStyleOption>
#include <QTabBar>
#include <QTimer>
#include <QToolButton>
#include <QVariantAnimation>
#include <QWheelEvent>

#include "uikit/Icons.h"
#include "uikit/Theme.h"

namespace uikit {
namespace {

constexpr auto kOpacityProp = "uikit_scrollbar_opacity";
constexpr auto kPrimaryProp = "primary";
constexpr auto kPaddedProp = "uikit_popup_padded";
constexpr auto kPlacedProp = "uikit_menu_placed";
constexpr auto kKeyboardFocusProp = "uikit_keyboard_focus";
// Set on a list while it or an editor in it has focus, for style sheets that draw its items.
constexpr auto kViewFocusProp = "uikit_view_focus";
// The gap between a menu's panel and what opened it, as on macOS.
constexpr int kMenuGap = metric::s4;
// A submenu's panel starts this far past its parent's.
constexpr int kSubMenuGap = 2;

constexpr int kScrollExtent = 12;
constexpr int kThumbThin = 6;
constexpr int kThumbWide = 8;
constexpr int kThumbMin = 32;
constexpr qreal kThumbAlphaDark = 0.35;
constexpr qreal kThumbAlphaLight = 0.30;
constexpr int kShadowLayers = 8;
constexpr int kIndicator = 14;  // a check box or radio, the size macOS draws them
constexpr int kIndicatorRadius = metric::radiusSmall;
constexpr int kMenuPadX = metric::s4;
constexpr int kMenuPadY = metric::s4;
constexpr int kMenuItemRadius = metric::radiusSmall;
constexpr int kSeparatorHeight = metric::s8 + metric::hairline;  // a hairline with 4 px either side
constexpr int kMinButtonWidth = 72;
constexpr int kComboArrowWidth = 22;  // the stacked chevrons and room either side
constexpr int kMenuTextMax = 360;  // a menu label wider than this shortens
constexpr int kSpinStepWidth = kComboArrowWidth;  // steppers match a pop-up button's chevrons

QColor withAlpha(QColor c, qreal factor) {
    c.setAlphaF(c.alphaF() * factor);
    return c;
}

// A stack of fading rounded rects reads as a soft blur without any filter.
void drawSoftShadow(QPainter* p, const QRectF& body, qreal radius) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(Qt::NoPen);
    const QColor shadow = color(Token::Shadow);
    const qreal step = qreal(metric::popupShadow) / kShadowLayers;
    for (int i = kShadowLayers; i >= 1; --i) {
        const qreal grow = i * step;
        const qreal falloff = 1.0 - qreal(i) / (kShadowLayers + 1);
        p->setBrush(withAlpha(shadow, falloff * falloff / 3.0));
        p->drawRoundedRect(body.adjusted(-grow, -grow + 2, grow, grow + 2), radius + grow, radius + grow);
    }
    p->restore();
}

void drawPopupPanel(QPainter* p, const QRect& rect) {
    p->save();
    p->setCompositionMode(QPainter::CompositionMode_Source);
    p->fillRect(rect, Qt::transparent);
    p->setCompositionMode(QPainter::CompositionMode_SourceOver);
    p->setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(rect).adjusted(metric::popupShadow, metric::popupShadow,
                                              -metric::popupShadow, -metric::popupShadow);
    drawSoftShadow(p, body, metric::radiusPopover);
    p->setPen(QPen(color(Token::Separator), metric::hairline));
    p->setBrush(color(Token::BgElevated));
    p->drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), metric::radiusPopover, metric::radiusPopover);
    p->restore();
}

void drawFocusRing(QPainter* p, const QRectF& body, qreal radius) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(withAlpha(color(Token::Accent), metric::focusRingOpacity), metric::focusRingWidth));
    p->setBrush(Qt::NoBrush);
    const qreal out = metric::focusRingOffset + metric::focusRingWidth / 2.0;
    p->drawRoundedRect(body.adjusted(-out, -out, out, out), radius + out, radius + out);
    p->restore();
}

// A button, check box or pop-up rings only when the keyboard put focus there. Text
// fields ring whenever they have focus, since that's where typing goes.
bool ringsFor(const QStyleOption* option, const QWidget* widget) {
    return (option->state & QStyle::State_HasFocus) && hasKeyboardFocus(widget);
}

// Shared body for buttons, fields and pop-ups.
void drawControlBody(QPainter* p, const QRect& rect, bool hovered, bool pressed, bool primary) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(rect).adjusted(0.5, 0.5, -0.5, -0.5);
    if (primary) {
        p->setPen(Qt::NoPen);
        p->setBrush(pressed ? color(Token::Accent).darker(115)
                            : hovered ? color(Token::Accent).lighter(110) : color(Token::Accent));
    } else {
        p->setPen(QPen(color(Token::ControlBorder), metric::hairline));
        p->setBrush(color(hovered || pressed ? Token::ControlFillHover : Token::ControlFill));
    }
    p->drawRoundedRect(body, metric::radiusControl, metric::radiusControl);
    p->restore();
}

QRect controlBody(const QRect& rect) {
    return rect.adjusted(metric::focusInset, metric::focusInset, -metric::focusInset, -metric::focusInset);
}

void drawIconCentered(QPainter* p, const QRect& rect, const QString& name, int size, const QColor& tint) {
    const qreal dpr = p->device()->devicePixelRatioF();
    p->drawPixmap(rect.left() + (rect.width() - size) / 2, rect.top() + (rect.height() - size) / 2,
                  icons::pixmap(name, size, tint, dpr));
}

// Keeps a scrollbar visible while scrolling, then fades it out.
class ScrollBarFader : public QObject {
public:
    explicit ScrollBarFader(QScrollBar* bar)
        : QObject(bar), bar_(bar), fade_(new QVariantAnimation(this)), hold_(new QTimer(this)) {
        setObjectName(QStringLiteral("ScrollBarFader"));
        bar->setProperty(kOpacityProp, 0.0);
        bar->installEventFilter(this);
        fade_->setDuration(metric::motionPanel);
        fade_->setEasingCurve(QEasingCurve::OutCubic);
        connect(fade_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
            bar_->setProperty(kOpacityProp, value);
            bar_->update();
        });
        hold_->setSingleShot(true);
        hold_->setInterval(metric::scrollbarHoldMs);
        connect(hold_, &QTimer::timeout, this, [this] {
            if (bar_->underMouse() || bar_->isSliderDown()) hold_->start();
            else fadeTo(0.0);
        });
        connect(bar, &QScrollBar::valueChanged, this, &ScrollBarFader::reveal);
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Enter || event->type() == QEvent::MouseButtonPress) reveal();
        return false;
    }

public:
    void reveal() {
        fadeTo(1.0);
        hold_->start();
    }

private:
    void fadeTo(qreal value) {
        const qreal now = bar_->property(kOpacityProp).toReal();
        if (qFuzzyCompare(now, value)) return;
        fade_->stop();
        fade_->setStartValue(now);
        fade_->setEndValue(value);
        fade_->start();
    }

    QScrollBar* bar_;
    QVariantAnimation* fade_;
    QTimer* hold_;
};

// Grows the combo popup outward so its list keeps its size inside the shadow.
class ComboPopupPadding : public QObject {
public:
    explicit ComboPopupPadding(QWidget* container) : QObject(container), container_(container) {
        container->installEventFilter(this);
        if (QLayout* layout = container->layout()) {
            const int m = metric::popupShadow + metric::s4;
            layout->setContentsMargins(m, m, m, m);
        }
    }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() == QEvent::Show) {
            const int m = metric::popupShadow + metric::s4;
            QRect geometry = container_->geometry().adjusted(-m, -m, m, m);
            auto* combo = qobject_cast<QComboBox*>(container_->parentWidget());
            auto* view = container_->findChild<QAbstractItemView*>();
            if (combo && view && combo->count() > 0) {
                // Each row as tall as it is: a separator is far shorter than an item.
                const int rows = qMin(combo->count(), combo->maxVisibleItems());
                int list = 0;
                for (int i = 0; i < rows; ++i) list += view->sizeHintForRow(i);
                const int frame = qobject_cast<QFrame*>(view) ? 2 * static_cast<QFrame*>(view)->frameWidth() : 0;
                list += frame;
                geometry.setHeight(qMax(geometry.height(), list + 2 * m));
                // Never narrower than its longest item: a button sized to its text leaves
                // the list too little room for the item's padding and check.
                int widest = view->sizeHintForColumn(0) + frame;
                if (combo->count() > rows) widest += view->style()->pixelMetric(QStyle::PM_ScrollBarExtent, nullptr, view);
                geometry.setWidth(qMax(geometry.width(), widest + 2 * m));
            }
            container_->setGeometry(geometry);
        }
        return false;
    }

private:
    QWidget* container_;
};

// Qt places a menu's window, shadow margin and all, where the panel should go.
// Pull it back so the panel sits just below what opened it. Submenus already
// line up with their item; PM_SubMenuOverlap sets how close they sit.
class MenuPlacement : public QObject {
public:
    explicit MenuPlacement(QMenu* menu) : QObject(menu), menu_(menu) { menu->installEventFilter(this); }

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        if (event->type() != QEvent::Show) return false;
        const bool submenu = qobject_cast<QMenu*>(menu_->parentWidget()) && menu_->menuAction() &&
                             menu_->parentWidget()->isVisible();
        if (!submenu) menu_->move(menu_->pos() + QPoint(-metric::popupShadow, kMenuGap - metric::popupShadow));
        return false;
    }

private:
    QMenu* menu_;
};

// Top-level popups draw their own rounded panel and shadow.
void makePopupTranslucent(QWidget* widget) {
    widget->setAttribute(Qt::WA_TranslucentBackground);
    widget->setWindowFlag(Qt::FramelessWindowHint);
    widget->setWindowFlag(Qt::NoDropShadowWindowHint);
}

bool viewFocused(const QWidget* view);

// Notes how each widget last took focus, so rings show for the keyboard only, and
// repaints a list as it gains or loses focus, since its selection changes color.
class FocusWatcher : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        const QEvent::Type type = event->type();
        if (type == QEvent::Wheel) return passWheel(watched, event);
        if (type != QEvent::FocusIn && type != QEvent::FocusOut) return false;
        auto* widget = qobject_cast<QWidget*>(watched);
        if (!widget) return false;
        const Qt::FocusReason reason = static_cast<QFocusEvent*>(event)->reason();
        // A window or popup handing focus back keeps what the widget had.
        if (type == QEvent::FocusIn && reason != Qt::ActiveWindowFocusReason && reason != Qt::PopupFocusReason)
            widget->setProperty(kKeyboardFocusProp, reason == Qt::TabFocusReason || reason == Qt::BacktabFocusReason ||
                                                        reason == Qt::ShortcutFocusReason);
        QAbstractItemView* outer = nullptr;
        for (QWidget* w = widget; w && !w->isWindow(); w = w->parentWidget())
            if (auto* view = qobject_cast<QAbstractItemView*>(w)) outer = view;
        if (outer) {
            // Lists whose items the style sheet draws pick their selection by this property.
            const bool focused = viewFocused(outer);
            if (qobject_cast<QListView*>(outer) && outer->property(kViewFocusProp).toBool() != focused) {
                outer->setProperty(kViewFocusProp, focused);
                outer->style()->unpolish(outer);
                outer->style()->polish(outer);
            }
            outer->viewport()->update();
            for (QAbstractItemView* inner : outer->findChildren<QAbstractItemView*>()) inner->viewport()->update();
        }
        return false;
    }

private:
    // Pop-up buttons and spin boxes change with the wheel only while focused; otherwise
    // the wheel goes on to the view they sit in, as on the Mac.
    static bool passWheel(QObject* watched, QEvent* event) {
        auto* widget = qobject_cast<QWidget*>(watched);
        if (!widget || widget->hasFocus()) return false;
        if (!qobject_cast<QComboBox*>(widget) && !qobject_cast<QAbstractSpinBox*>(widget)) return false;
        const auto* wheel = static_cast<QWheelEvent*>(event);
        QPointF at = wheel->position();
        for (QWidget* w = widget; !w->isWindow() && !w->testAttribute(Qt::WA_NoMousePropagation) && w->parentWidget();) {
            at = w->mapToParent(at);
            w = w->parentWidget();
            QWheelEvent passed(at, wheel->globalPosition(), wheel->pixelDelta(), wheel->angleDelta(), wheel->buttons(),
                               wheel->modifiers(), wheel->phase(), wheel->inverted(), wheel->source());
            QApplication::sendEvent(w, &passed);
            if (passed.isAccepted()) break;
        }
        event->accept();
        return true;
    }
};

// A view's focus includes an editor open in one of its cells, and a view laid over
// another, like a grid's pinned columns, shares the focus of the one it sits on.
bool viewFocused(const QWidget* view) {
    const QWidget* focus = QApplication::focusWidget();
    if (!view || !focus) return false;
    for (const QWidget* w = view; w && !w->isWindow(); w = w->parentWidget())
        if (qobject_cast<const QAbstractItemView*>(w) && (focus == w || w->isAncestorOf(focus))) return true;
    return false;
}

}  // namespace

bool hasKeyboardFocus(const QWidget* widget) {
    return widget && widget->hasFocus() && widget->property(kKeyboardFocusProp).toBool();
}

QColor selectionFill(const QWidget* view) {
    if (!viewFocused(view)) return color(Token::HoverTint);
    QColor fill = color(Token::AccentSoft);
    fill.setAlpha(metric::focusedSelectionAlpha);
    return fill;
}

void paintCurrentRing(QPainter* p, const QRect& rect) {
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(QPen(color(Token::Accent), metric::focusRingWidth));
    p->setBrush(Qt::NoBrush);
    const qreal in = metric::focusRingWidth / 2.0;
    p->drawRoundedRect(QRectF(rect).adjusted(in, in, -in, -in), metric::radiusSmall, metric::radiusSmall);
    p->restore();
}

Style::Style() : QProxyStyle(QStyleFactory::create(QStringLiteral("Fusion"))) {}

void Style::polish(QApplication* app) {
    QProxyStyle::polish(app);
    static QObject* watcher = nullptr;
    if (!watcher) {
        watcher = new FocusWatcher(app);
        app->installEventFilter(watcher);
    }
}

void Style::polish(QWidget* widget) {
    QProxyStyle::polish(widget);
    if (auto* bar = qobject_cast<QScrollBar*>(widget)) {
        // Polish runs again on every theme switch.
        if (!bar->property(kOpacityProp).isValid()) new ScrollBarFader(bar);
        bar->setAttribute(Qt::WA_Hover);
    } else if (auto* menu = qobject_cast<QMenu*>(widget)) {
        makePopupTranslucent(widget);
        if (!menu->property(kPlacedProp).toBool()) {
            menu->setProperty(kPlacedProp, true);
            new MenuPlacement(menu);
        }
    } else if (widget->inherits("QTipLabel")) {
        makePopupTranslucent(widget);
    } else if (widget->inherits("QComboBoxPrivateContainer")) {
        makePopupTranslucent(widget);
        if (!widget->property(kPaddedProp).toBool()) {
            widget->setProperty(kPaddedProp, true);
            new ComboPopupPadding(widget);
        }
    } else if (qobject_cast<QComboBox*>(widget) || qobject_cast<QAbstractSpinBox*>(widget) ||
               qobject_cast<QLineEdit*>(widget) || qobject_cast<QPushButton*>(widget)) {
        widget->setAttribute(Qt::WA_Hover);
        // The wheel never focuses them, so it can't change one by passing over it.
        if ((qobject_cast<QComboBox*>(widget) || qobject_cast<QAbstractSpinBox*>(widget)) &&
            widget->focusPolicy() == Qt::WheelFocus)
            widget->setFocusPolicy(Qt::StrongFocus);
    }
}

int Style::pixelMetric(PixelMetric which, const QStyleOption* option, const QWidget* widget) const {
    switch (which) {
    case PM_ScrollBarExtent:
        return kScrollExtent;
    case PM_ScrollBarSliderMin:
        return kThumbMin;
    case PM_ScrollView_ScrollBarOverlap:
        return kScrollExtent;
    case PM_ScrollView_ScrollBarSpacing:
        return 0;
    case PM_MenuScrollerHeight:
        // Combo popups scroll by wheel and keys; the arrow strip only steals rows.
        if (widget && widget->inherits("QComboBoxPrivateScroller")) return 0;
        break;
    case PM_MenuPanelWidth:
        return metric::popupShadow;
    case PM_MenuHMargin:
        return kMenuPadX;
    case PM_MenuVMargin:
        return kMenuPadY;
    case PM_SubMenuOverlap:
        // Qt adds this past the item's right edge, which sits a margin inside the
        // panel, and the submenu's own shadow comes before its panel.
        return kMenuPadX + kSubMenuGap - metric::popupShadow - 1;
    case PM_ToolTipLabelFrameWidth:
        return metric::popupShadow + metric::s4;
    case PM_IndicatorWidth:
    case PM_IndicatorHeight:
    case PM_ExclusiveIndicatorWidth:
    case PM_ExclusiveIndicatorHeight:
        return kIndicator;
    case PM_CheckBoxLabelSpacing:
    case PM_RadioButtonLabelSpacing:
        return metric::s8;
    case PM_DefaultFrameWidth:
        if (qobject_cast<const QLineEdit*>(widget)) return 0;
        break;
    case PM_SmallIconSize:
    case PM_ButtonIconSize:
    case PM_ToolBarIconSize:
        return metric::icon;
    case PM_FocusFrameHMargin:
        // Item views space a row's box, icon and label by twice this plus 2. A checkable
        // row, or one with an icon, gets a checkbox's gap between them; Fusion would pack
        // them 2 px apart, the icon touching its label.
        if (const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option);
            item && (item->features & (QStyleOptionViewItem::HasCheckIndicator | QStyleOptionViewItem::HasDecoration)))
            return metric::s8 / 2 - 1;
        return 0;
    case PM_FocusFrameVMargin:
        return 0;
    default:
        break;
    }
    return QProxyStyle::pixelMetric(which, option, widget);
}

int Style::styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                     QStyleHintReturn* returnData) const {
    switch (hint) {
    case SH_ScrollBar_Transient:
        return 1;
    case SH_Widget_Animation_Duration:
        return metric::motionHover;
    case SH_ToolTip_WakeUpDelay:
        return 500;
    case SH_ToolTip_Mask:
    case SH_Menu_Mask:
    case SH_ComboBox_PopupFrameStyle:
        return 0;
    case SH_Menu_Scrollable:
        return 1;
    case SH_ComboBox_Popup:
        return 1;
    case SH_UnderlineShortcut:
        return 0;
    case SH_DialogButtonBox_ButtonsHaveIcons:
        return 0;
    default:
        return QProxyStyle::styleHint(hint, option, widget, returnData);
    }
}

QSize Style::sizeFromContents(ContentsType type, const QStyleOption* option, const QSize& size,
                              const QWidget* widget) const {
    const int controlOuter = metric::controlHeight + 2 * metric::focusInset;
    switch (type) {
    case CT_PushButton: {
        QSize s = QProxyStyle::sizeFromContents(type, option, size, widget);
        s.setHeight(controlOuter);
        s.setWidth(qMax(size.width() + 2 * metric::s16, kMinButtonWidth) + 2 * metric::focusInset);
        return s;
    }
    case CT_ComboBox: {
        // The longest item, its padding and the arrow, so a pop-up never cuts its text.
        QSize s = QProxyStyle::sizeFromContents(type, option, size, widget);
        s.setHeight(controlOuter);
        s.setWidth(qMax(s.width(), size.width() + metric::s8 + metric::s4 + kComboArrowWidth) + 2 * metric::focusInset);
        return s;
    }
    case CT_LineEdit:
    case CT_SpinBox: {
        QSize s = QProxyStyle::sizeFromContents(type, option, size, widget);
        s.setHeight(controlOuter);
        s.rwidth() += 2 * metric::focusInset;
        return s;
    }
    case CT_MenuItem: {
        const auto* item = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
        if (item && item->menuItemType == QStyleOptionMenuItem::Separator)
            return {size.width(), kSeparatorHeight};
        // Qt measured the label in the menu's font; drawMenuItem draws it in the UI face,
        // which can be wider, so the label is measured again in that.
        int text = size.width();
        int tab = item ? item->reservedShortcutWidth : 0;
        if (item) {
            const QFontMetrics ui(font(FontRole::Ui));
            const qsizetype split = item->text.indexOf(QLatin1Char('\t'));
            text = qMax(text, ui.horizontalAdvance(split >= 0 ? item->text.left(split) : item->text));
            text = qMin(text, kMenuTextMax);  // longer labels shorten in the middle
            if (split >= 0 && tab > 0) tab = qMax(tab, ui.horizontalAdvance(keyText(item->text.mid(split + 1))));
        }
        const int w = metric::icon + metric::s8 + text + tab + metric::s24 + 2 * metric::s8;
        return {w, metric::menuRow};
    }
    default:
        return QProxyStyle::sizeFromContents(type, option, size, widget);
    }
}

QRect Style::subControlRect(ComplexControl control, const QStyleOptionComplex* option,
                            SubControl subControl, const QWidget* widget) const {
    if (control == CC_ScrollBar) {
        const auto* bar = qstyleoption_cast<const QStyleOptionSlider*>(option);
        if (!bar) return {};
        const bool horizontal = bar->orientation == Qt::Horizontal;
        const int length = horizontal ? bar->rect.width() : bar->rect.height();
        const qint64 range = qint64(bar->maximum) - bar->minimum;
        int thumb = length;
        if (range > 0)
            thumb = qMax(kThumbMin, int(qint64(bar->pageStep) * length / (range + bar->pageStep)));
        thumb = qMin(thumb, length);
        const int start = sliderPositionFromValue(bar->minimum, bar->maximum, bar->sliderPosition,
                                                  length - thumb, bar->upsideDown);
        const auto along = [&](int from, int to) {
            return horizontal ? QRect(from, 0, to - from, bar->rect.height())
                              : QRect(0, from, bar->rect.width(), to - from);
        };
        switch (subControl) {
        case SC_ScrollBarSlider:
            return along(start, start + thumb);
        case SC_ScrollBarSubPage:
            return along(0, start);
        case SC_ScrollBarAddPage:
            return along(start + thumb, length);
        case SC_ScrollBarGroove:
            return bar->rect;
        default:
            return {};
        }
    }
    if (control == CC_ComboBox) {
        const QRect body = controlBody(option->rect);
        const auto* combo = qstyleoption_cast<const QStyleOptionComboBox*>(option);
        switch (subControl) {
        case SC_ComboBoxFrame:
            return body;
        case SC_ComboBoxArrow:
            return QRect(body.right() - kComboArrowWidth + 1, body.top(), kComboArrowWidth, body.height());
        case SC_ComboBoxEditField: {
            // A field's text sits 2 px inside its edit rect (QLineEdit's own margin) and Fusion's
            // label 1 px inside, so a read-only pop-up's rect starts 1 px further in to match.
            constexpr int kLabelToField = 1;
            const int pad = combo && combo->editable ? metric::s8 : metric::s8 + kLabelToField;
            return body.adjusted(pad, 0, -kComboArrowWidth, 0);
        }
        case SC_ComboBoxListBoxPopup:
            return option->rect;
        default:
            break;
        }
    }
    if (control == CC_SpinBox) {
        const QRect body = controlBody(option->rect);
        const int mid = body.top() + body.height() / 2;
        const int left = body.right() - kSpinStepWidth + 1;
        switch (subControl) {
        case SC_SpinBoxFrame:
            return body;
        case SC_SpinBoxUp:
            return QRect(left, body.top(), kSpinStepWidth, mid - body.top());
        case SC_SpinBoxDown:
            return QRect(left, mid, kSpinStepWidth, body.bottom() - mid + 1);
        case SC_SpinBoxEditField:
            return body.adjusted(metric::s8, 0, -kSpinStepWidth - metric::s4, 0);
        default:
            break;
        }
    }
    return QProxyStyle::subControlRect(control, option, subControl, widget);
}

QRect Style::subElementRect(SubElement element, const QStyleOption* option, const QWidget* widget) const {
    // Where a tab bar cuts a tab off: wide enough for a soft fade, not a sliver.
    if (element == SE_TabBarTearIndicatorLeft || element == SE_TabBarTearIndicatorRight) {
        const QRect r = option->rect;
        if (element == SE_TabBarTearIndicatorLeft) return QRect(r.left(), r.top(), metric::fadeSize, r.height());
        // The right one ends where the scroll buttons start, not under them.
        int end = r.right() + 1;
        if (widget)
            for (const QToolButton* button : widget->findChildren<QToolButton*>(Qt::FindDirectChildrenOnly))
                if (button->isVisible()) end = qMin(end, button->x());
        return QRect(end - metric::fadeSize, r.top(), metric::fadeSize, r.height());
    }
    if (element == SE_LineEditContents) {
        // Embedded fields already sit inside their parent control's edit rect.
        if (widget && (qobject_cast<const QAbstractSpinBox*>(widget->parentWidget()) ||
                       qobject_cast<const QComboBox*>(widget->parentWidget())))
            return option->rect;
        return controlBody(option->rect).adjusted(metric::s8, 0, -metric::s8, 0);
    }
    if (element == SE_PushButtonContents) return controlBody(option->rect);
    if (element == SE_ShapedFrameContents && qobject_cast<const QLineEdit*>(widget)) return option->rect;
    // A checkable row's icon: Qt puts the extra margin after it, so it's moved over to
    // keep a checkbox's gap from the box, which leaves the label a margin's gap.
    if (element == SE_ItemViewItemDecoration) {
        const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option);
        if (item && (item->features & QStyleOptionViewItem::HasCheckIndicator) && item->direction == Qt::LeftToRight) {
            const QRect icon = QProxyStyle::subElementRect(element, option, widget);
            const QRect box = QProxyStyle::subElementRect(SE_ItemViewItemCheckIndicator, option, widget);
            return icon.translated(qMax(0, pixelMetric(PM_CheckBoxLabelSpacing, option, widget) - (icon.left() - box.right() - 1)), 0);
        }
    }
    return QProxyStyle::subElementRect(element, option, widget);
}

void Style::drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* p,
                          const QWidget* widget) const {
    switch (element) {
    case PE_PanelMenu:
        drawPopupPanel(p, option->rect);
        return;
    case PE_FrameMenu:
    case PE_FrameFocusRect:
        return;
    case PE_PanelTipLabel:
        drawPopupPanel(p, option->rect);
        return;
    case PE_PanelLineEdit: {
        const QRect body = controlBody(option->rect);
        const bool hovered = option->state & State_MouseOver;
        const bool focused = option->state & State_HasFocus;
        // Inside a spin box or combo the parent control draws the body.
        if (widget && (qobject_cast<const QAbstractSpinBox*>(widget->parentWidget()) ||
                       qobject_cast<const QComboBox*>(widget->parentWidget())))
            return;
        drawControlBody(p, body, hovered && !focused, false, false);
        if (focused) drawFocusRing(p, body, metric::radiusControl);
        return;
    }
    case PE_FrameLineEdit:
        return;
    case PE_IndicatorTabTear:
    case PE_IndicatorTabTearRight: {
        // A tab cut off at the edge fades out, as other overflowing content does, instead of
        // ending mid-icon or showing a tear mark.
        const QRect r = option->rect;
        const bool left = element == PE_IndicatorTabTear;
        QLinearGradient fade(left ? r.topLeft() : r.topRight(), left ? r.topRight() : r.topLeft());
        QColor solid = color(Token::BgWindow);
        QColor clear = solid;
        clear.setAlpha(0);
        fade.setColorAt(0, solid);
        fade.setColorAt(1, clear);
        p->fillRect(r, fade);
        return;
    }
    case PE_IndicatorArrowLeft:
    case PE_IndicatorArrowRight:
        // A tab bar's scroll buttons.
        if (widget && qobject_cast<const QTabBar*>(widget->parentWidget())) {
            const bool left = element == PE_IndicatorArrowLeft;
            const bool enabled = option->state & State_Enabled;
            drawIconCentered(p, option->rect, left ? QStringLiteral("chevron-left") : QStringLiteral("chevron-right"),
                             metric::icon, color(enabled ? Token::TextSecondary : Token::TextDisabled));
            return;
        }
        break;
    case PE_PanelItemViewItem:
    case PE_PanelItemViewRow: {
        // Selections as macOS lists show them: the soft accent while the list has focus,
        // gray while it doesn't.
        const auto* item = qstyleoption_cast<const QStyleOptionViewItem*>(option);
        const auto* view = qobject_cast<const QAbstractItemView*>(widget);
        if (!item || !view) break;
        const bool selected = option->state & State_Selected;
        if (element == PE_PanelItemViewRow) {
            if (selected && proxy()->styleHint(SH_ItemView_ShowDecorationSelected, option, widget))
                p->fillRect(option->rect, selectionFill(view));
            else if (item->features & QStyleOptionViewItem::Alternate)
                p->fillRect(option->rect, option->palette.brush(QPalette::AlternateBase));
            return;
        }
        if (item->backgroundBrush.style() != Qt::NoBrush) {
            const QPointF origin = p->brushOrigin();
            p->setBrushOrigin(option->rect.topLeft());
            p->fillRect(option->rect, item->backgroundBrush);
            p->setBrushOrigin(origin);
        }
        if (selected) p->fillRect(option->rect, selectionFill(view));
        // With nothing selected, the keyboard's place is a ring: around the cell in a
        // grid, around the row in a list or tree.
        const QItemSelectionModel* selection = view->selectionModel();
        if ((option->state & State_HasFocus) && hasKeyboardFocus(view) && selection && !selection->hasSelection()) {
            QRect ring = option->rect;
            if (!qobject_cast<const QTableView*>(view)) ring = QRect(0, ring.top(), view->viewport()->width(), ring.height());
            paintCurrentRing(p, ring);
        }
        return;
    }
    case PE_IndicatorBranch: {
        // The sidebars' chevrons, not Fusion's triangles.
        if (!(option->state & State_Children)) return;
        const int size = option->rect.width() >= metric::icon ? metric::icon : metric::iconSmall;
        drawIconCentered(p, option->rect,
                         option->state & State_Open ? QStringLiteral("chevron-down") : QStringLiteral("chevron-right"), size,
                         color(Token::TextTertiary));
        return;
    }
    case PE_PanelButtonCommand: {
        const QRect body = controlBody(option->rect);
        const auto* button = qstyleoption_cast<const QStyleOptionButton*>(option);
        const bool primary = (widget && widget->property(kPrimaryProp).toBool()) ||
                             (button && (button->features & QStyleOptionButton::DefaultButton));
        const bool enabled = option->state & State_Enabled;
        // Disabled, even a primary button is a plain one with dimmed text, not a faded blue.
        drawControlBody(p, body, enabled && (option->state & State_MouseOver), enabled && (option->state & State_Sunken),
                        primary && enabled);
        if (ringsFor(option, widget)) drawFocusRing(p, body, metric::radiusControl);
        return;
    }
    case PE_IndicatorCheckBox: {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool on = option->state & (State_On | State_NoChange);
        const bool enabled = option->state & State_Enabled;
        if (!enabled) p->setOpacity(p->opacity() * 0.5);
        // An empty box needs an edge that shows on a filled list or pane too: the control
        // border alone (white at 8% on dark) all but vanishes there.
        p->setPen(on ? QPen(Qt::NoPen) : QPen(color(Token::TextTertiary), metric::hairline));
        p->setBrush(on ? color(Token::Accent) : color(Token::ControlFill));
        p->drawRoundedRect(box, kIndicatorRadius, kIndicatorRadius);
        if (option->state & State_On) {
            drawIconCentered(p, option->rect.adjusted(0, 0, -1, -1), QStringLiteral("check"), 12,
                             color(Token::OnAccent));
        } else if (option->state & State_NoChange) {
            drawIconCentered(p, option->rect.adjusted(0, 0, -1, -1), QStringLiteral("minus"), 12,
                             color(Token::OnAccent));
        }
        if (ringsFor(option, widget)) drawFocusRing(p, box, kIndicatorRadius);
        p->restore();
        return;
    }
    case PE_IndicatorRadioButton: {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(option->rect).adjusted(0.5, 0.5, -0.5, -0.5);
        const bool on = option->state & State_On;
        if (!(option->state & State_Enabled)) p->setOpacity(p->opacity() * 0.5);
        p->setPen(on ? QPen(Qt::NoPen) : QPen(color(Token::ControlBorder), metric::hairline));
        p->setBrush(on ? color(Token::Accent) : color(Token::ControlFill));
        p->drawEllipse(box);
        if (on) {
            p->setPen(Qt::NoPen);
            p->setBrush(color(Token::OnAccent));
            const qreal dot = kIndicator / 4.0;
            p->drawEllipse(box.center(), dot, dot);
        }
        if (ringsFor(option, widget)) drawFocusRing(p, box, kIndicator / 2.0);
        p->restore();
        return;
    }
    default:
        QProxyStyle::drawPrimitive(element, option, p, widget);
    }
}

void Style::drawMenuItem(const QStyleOption* option, QPainter* p, const QWidget* widget) const {
    const auto* item = qstyleoption_cast<const QStyleOptionMenuItem*>(option);
    if (!item) return;
    p->save();
    p->setRenderHint(QPainter::Antialiasing);

    if (item->menuItemType == QStyleOptionMenuItem::Separator) {
        const int y = item->rect.center().y();
        p->fillRect(item->rect.left() + metric::s8, y, item->rect.width() - 2 * metric::s8,
                    metric::hairline, color(Token::Separator));
        p->restore();
        return;
    }

    const bool enabled = item->state & State_Enabled;
    const bool active = enabled && (item->state & State_Selected);
    if (active) {
        p->setPen(Qt::NoPen);
        p->setBrush(color(Token::Accent));
        p->drawRoundedRect(item->rect, kMenuItemRadius, kMenuItemRadius);
    }
    const QColor text = active    ? color(Token::OnAccent)
                        : enabled ? color(Token::TextPrimary)
                                  : color(Token::TextDisabled);
    const QColor secondary = active ? color(Token::OnAccent) : color(Token::TextSecondary);

    const QRect row = item->rect.adjusted(metric::s8, 0, -metric::s8, 0);
    const QRect slot(row.left(), row.top(), metric::icon, row.height());
    if (item->checkType != QStyleOptionMenuItem::NotCheckable && item->checked)
        drawIconCentered(p, slot, QStringLiteral("check"), metric::icon, text);
    else if (!item->icon.isNull())
        p->drawPixmap(slot.left(), slot.center().y() - metric::icon / 2 + 1,
                      item->icon.pixmap(QSize(metric::icon, metric::icon), p->device()->devicePixelRatioF()));

    QString label = item->text;
    QString shortcut;
    const int tab = label.indexOf(QLatin1Char('\t'));
    if (tab >= 0) {
        shortcut = keyText(label.mid(tab + 1));
        label.truncate(tab);
    }
    const int flags = Qt::AlignVCenter | Qt::TextHideMnemonic | Qt::TextSingleLine;
    QRect textRect = row.adjusted(metric::icon + metric::s8, 0, 0, 0);
    p->setFont(font(FontRole::Ui));
    if (item->menuItemType == QStyleOptionMenuItem::SubMenu) {
        drawIconCentered(p, QRect(row.right() - metric::icon + 1, row.top(), metric::icon, row.height()),
                         QStringLiteral("chevron-right"), metric::icon, secondary);
        textRect.adjust(0, 0, -metric::icon, 0);
    }
    if (!shortcut.isEmpty()) {
        p->setPen(secondary);
        p->drawText(textRect, flags | Qt::AlignRight, shortcut);
    }
    // A label too long for the menu, like a 63-character schema name, shortens in the
    // middle with an ellipsis instead of being cut off at the edge.
    const QFontMetrics fm(p->font());
    const int room = textRect.width() - (shortcut.isEmpty() ? 0 : fm.horizontalAdvance(shortcut) + metric::s24);
    label = fm.elidedText(label, Qt::ElideMiddle, qMax(0, room), Qt::TextHideMnemonic);
    p->setPen(text);
    p->drawText(textRect, flags | Qt::AlignLeft, label);
    p->restore();
    Q_UNUSED(widget);
}

void Style::drawControl(ControlElement element, const QStyleOption* option, QPainter* p,
                        const QWidget* widget) const {
    switch (element) {
    case CE_MenuItem:
        drawMenuItem(option, p, widget);
        return;
    case CE_MenuEmptyArea:
    case CE_MenuScroller:
    case CE_MenuTearoff:
        return;
    case CE_ShapedFrame:
        if (qobject_cast<const QLineEdit*>(widget)) return;
        break;
    case CE_PushButtonLabel:
        if (const auto* button = qstyleoption_cast<const QStyleOptionButton*>(option)) {
            const bool primary = (widget && widget->property(kPrimaryProp).toBool()) ||
                                 (button->features & QStyleOptionButton::DefaultButton);
            if (primary && (button->state & State_Enabled)) {
                QStyleOptionButton copy(*button);
                copy.palette.setColor(QPalette::ButtonText, color(Token::OnAccent));
                QProxyStyle::drawControl(element, &copy, p, widget);
                return;
            }
        }
        break;
    default:
        break;
    }
    QProxyStyle::drawControl(element, option, p, widget);
}

// A scroll area that asked for its bars to stay (Settings > Table) shows them whole.
bool alwaysShown(const QWidget* bar) {
    for (const QWidget* w = bar; w; w = w->parentWidget())
        if (qobject_cast<const QAbstractScrollArea*>(w)) return w->property("uikit_scrollbarsShown").toBool();
    return false;
}

void Style::drawScrollBar(const QStyleOptionComplex* option, QPainter* p, const QWidget* widget) const {
    const qreal opacity = !widget ? 1.0 : alwaysShown(widget) ? 1.0 : widget->property(kOpacityProp).toReal();
    if (opacity <= 0.0) return;
    const auto* bar = qstyleoption_cast<const QStyleOptionSlider*>(option);
    if (!bar || bar->maximum == bar->minimum) return;

    const bool wide = option->state & (State_MouseOver | State_Sunken);
    const int thickness = wide ? kThumbWide : kThumbThin;
    QRect thumb = subControlRect(CC_ScrollBar, option, SC_ScrollBarSlider, widget);
    const int inset = metric::s4 / 2;
    if (bar->orientation == Qt::Vertical)
        thumb = QRect(option->rect.right() - inset - thickness + 1, thumb.top() + inset, thickness,
                      thumb.height() - 2 * inset);
    else
        thumb = QRect(thumb.left() + inset, option->rect.bottom() - inset - thickness + 1,
                      thumb.width() - 2 * inset, thickness);

    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setPen(Qt::NoPen);
    QColor fill = color(Token::TextPrimary);
    fill.setAlphaF(Theme::instance().isDark() ? kThumbAlphaDark : kThumbAlphaLight);
    p->setOpacity(p->opacity() * opacity);
    p->setBrush(fill);
    p->drawRoundedRect(thumb, thickness / 2.0, thickness / 2.0);
    p->restore();
}

void Style::drawComboBox(const QStyleOptionComplex* option, QPainter* p, const QWidget* widget) const {
    const auto* combo = qstyleoption_cast<const QStyleOptionComboBox*>(option);
    if (!combo) return;
    const QRect body = subControlRect(CC_ComboBox, option, SC_ComboBoxFrame, widget);
    const bool enabled = option->state & State_Enabled;
    if (!enabled) p->setOpacity(p->opacity() * 0.5);
    drawControlBody(p, body, enabled && (option->state & State_MouseOver), option->state & State_Sunken, false);
    // An editable pop-up is a text field and rings whenever focused; a plain one, from the keyboard.
    if ((option->state & State_HasFocus) && (combo->editable || hasKeyboardFocus(widget)))
        drawFocusRing(p, body, metric::radiusControl);

    // The stacked chevrons of a macOS pop-up button.
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    const QRect arrow = subControlRect(CC_ComboBox, option, SC_ComboBoxArrow, widget);
    const int half = arrow.height() / 2;
    const QColor tint = color(Token::TextSecondary);
    constexpr int kChevron = 12;
    constexpr int kChevronOverlap = 3;
    drawIconCentered(p, arrow.adjusted(0, 0, 0, -half + kChevronOverlap), QStringLiteral("chevron-up"), kChevron, tint);
    drawIconCentered(p, arrow.adjusted(0, half - kChevronOverlap, 0, 0), QStringLiteral("chevron-down"), kChevron, tint);
    p->restore();
}

void Style::drawSpinBox(const QStyleOptionComplex* option, QPainter* p, const QWidget* widget) const {
    const auto* spin = qstyleoption_cast<const QStyleOptionSpinBox*>(option);
    if (!spin) return;
    const QRect body = subControlRect(CC_SpinBox, option, SC_SpinBoxFrame, widget);
    const bool enabled = option->state & State_Enabled;
    if (!enabled) p->setOpacity(p->opacity() * 0.5);
    const bool focused = option->state & State_HasFocus;
    drawControlBody(p, body, enabled && (option->state & State_MouseOver) && !focused, false, false);
    if (focused) drawFocusRing(p, body, metric::radiusControl);

    if (spin->buttonSymbols == QAbstractSpinBox::NoButtons) return;
    const QRect up = subControlRect(CC_SpinBox, option, SC_SpinBoxUp, widget);
    const QRect down = subControlRect(CC_SpinBox, option, SC_SpinBoxDown, widget);
    // Stacked chevrons like a pop-up button's, with no dividers boxing them in; each
    // half still steps its own way.
    constexpr int kStepIcon = 12;
    constexpr int kStepOverlap = 3;  // the chevrons sit toward the middle, as on a pop-up button
    const auto tint = [&](SubControl sc) {
        const bool hot = (spin->activeSubControls & sc) && (option->state & State_MouseOver);
        return color(hot ? Token::TextPrimary : Token::TextSecondary);
    };
    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    drawIconCentered(p, up.adjusted(0, 0, 0, kStepOverlap), QStringLiteral("chevron-up"), kStepIcon, tint(SC_SpinBoxUp));
    drawIconCentered(p, down.adjusted(0, -kStepOverlap, 0, 0), QStringLiteral("chevron-down"), kStepIcon, tint(SC_SpinBoxDown));
    p->restore();
}

void Style::drawComplexControl(ComplexControl control, const QStyleOptionComplex* option, QPainter* p,
                               const QWidget* widget) const {
    switch (control) {
    case CC_ScrollBar:
        drawScrollBar(option, p, widget);
        return;
    case CC_ComboBox:
        drawComboBox(option, p, widget);
        return;
    case CC_SpinBox:
        drawSpinBox(option, p, widget);
        return;
    default:
        QProxyStyle::drawComplexControl(control, option, p, widget);
    }
}

void paintSoftShadow(QPainter* painter, const QRectF& body, qreal radius) { drawSoftShadow(painter, body, radius); }

QString keyText(const QKeySequence& keys) { return keyText(keys.toString(QKeySequence::NativeText)); }

QString keyText(const QString& qtText) {
    static const QList<std::pair<QRegularExpression, QString>> names{
        {QRegularExpression(QStringLiteral(R"((?<![A-Za-z])Return(?![A-Za-z]))")), QStringLiteral("Enter")},
        {QRegularExpression(QStringLiteral(R"((?<![A-Za-z])Del(?![A-Za-z]))")), QStringLiteral("Delete")},
        {QRegularExpression(QStringLiteral(R"((?<![A-Za-z])Ins(?![A-Za-z]))")), QStringLiteral("Insert")},
        {QRegularExpression(QStringLiteral(R"((?<![A-Za-z])PgUp(?![A-Za-z]))")), QStringLiteral("Page Up")},
        {QRegularExpression(QStringLiteral(R"((?<![A-Za-z])PgDown(?![A-Za-z]))")), QStringLiteral("Page Down")},
    };
    QString text = qtText;
    for (const auto& [pattern, name] : names) text.replace(pattern, name);
    return text;
}

QString menuText(QString name) {
    name.replace(u'\t', u' ');
    return name.replace(u'&', QStringLiteral("&&"));
}

void centerFormLabels(QFormLayout* form) {
    for (int row = 0; row < form->rowCount(); ++row) {
        QLayoutItem* label = form->itemAt(row, QFormLayout::LabelRole);
        QLayoutItem* field = form->itemAt(row, QFormLayout::FieldRole);
        auto* text = label ? qobject_cast<QLabel*>(label->widget()) : nullptr;
        if (!text || !field) continue;
        text->setAlignment((text->alignment() & Qt::AlignHorizontal_Mask) | Qt::AlignVCenter);
        text->setMinimumHeight(field->sizeHint().height());
    }
}

void revealScrollBar(QScrollBar* bar) {
    if (!bar || bar->maximum() <= bar->minimum()) return;  // nothing to scroll, nothing to show
    if (auto* fader = static_cast<ScrollBarFader*>(bar->findChild<QObject*>(QStringLiteral("ScrollBarFader"), Qt::FindDirectChildrenOnly)))
        fader->reveal();
}

}  // namespace uikit
