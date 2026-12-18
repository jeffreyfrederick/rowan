#pragma once

#include <QProxyStyle>
#include <QString>

class QFormLayout;
class QKeySequence;
class QScrollBar;

namespace uikit {

// The same soft shadow menus and popovers wear, for panels drawn in-window.
void paintSoftShadow(QPainter* painter, const QRectF& body, qreal radius);
// True while the widget has focus that came from the keyboard (Tab, Shift+Tab or a
// shortcut), not a click: the one rule for when a control draws its focus ring.
bool hasKeyboardFocus(const QWidget* widget);
// A list, tree or grid's selection: the soft accent while it has focus, gray while not.
QColor selectionFill(const QWidget* view);
// The 2 px accent ring on the current row of a list with nothing selected.
void paintCurrentRing(QPainter* painter, const QRect& rect);
// Overlay scrollbars show while scrolling; this shows one for a moment unasked, so
// a long text that opens at its top says there's more.
void revealScrollBar(QScrollBar* bar);
// QFormLayout puts a label a little above its field's text; this makes each label as
// tall as its field, so the label's centered text sits on the field's line.
void centerFormLabels(QFormLayout* form);
// A name someone chose (a column, a group, a file), as a menu item's text: & is
// doubled so R&D doesn't lose its & to a mnemonic, and a tab, which would start
// the shortcut column, becomes a space.
QString menuText(QString name);
// A shortcut as menus, tooltips and the keymap show it: Qt's text with Windows'
// key names, Enter for Return and Delete for Del, so they all read the same.
QString keyText(const QKeySequence& keys);
QString keyText(const QString& qtText);

// Fusion restyled from Theme tokens: controls, menus, tooltips and overlay
// scrollbars. Anything the QSS doesn't cover is painted here.
class Style : public QProxyStyle {
    Q_OBJECT
public:
    Style();

    void polish(QWidget* widget) override;
    void polish(QApplication* app) override;
    using QProxyStyle::polish;

    int pixelMetric(PixelMetric metric, const QStyleOption* option,
                    const QWidget* widget) const override;
    int styleHint(StyleHint hint, const QStyleOption* option, const QWidget* widget,
                  QStyleHintReturn* returnData) const override;
    QSize sizeFromContents(ContentsType type, const QStyleOption* option, const QSize& size,
                           const QWidget* widget) const override;
    QRect subControlRect(ComplexControl control, const QStyleOptionComplex* option,
                         SubControl subControl, const QWidget* widget) const override;
    QRect subElementRect(SubElement element, const QStyleOption* option,
                         const QWidget* widget) const override;

    void drawPrimitive(PrimitiveElement element, const QStyleOption* option, QPainter* painter,
                       const QWidget* widget) const override;
    void drawControl(ControlElement element, const QStyleOption* option, QPainter* painter,
                     const QWidget* widget) const override;
    void drawComplexControl(ComplexControl control, const QStyleOptionComplex* option,
                            QPainter* painter, const QWidget* widget) const override;

private:
    void drawMenuItem(const QStyleOption* option, QPainter* painter, const QWidget* widget) const;
    void drawScrollBar(const QStyleOptionComplex* option, QPainter* painter,
                       const QWidget* widget) const;
    void drawComboBox(const QStyleOptionComplex* option, QPainter* painter,
                      const QWidget* widget) const;
    void drawSpinBox(const QStyleOptionComplex* option, QPainter* painter,
                     const QWidget* widget) const;
};

}  // namespace uikit
