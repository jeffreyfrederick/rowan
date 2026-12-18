#pragma once

#include <QAbstractButton>
#include <QPainter>

#include "uikit/Icons.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

// A menu's current choice and a chevron, no frame: the sidebar's schema, the run
// bar's row limit.
class MenuChip : public QAbstractButton {
public:
    explicit MenuChip(QWidget* parent) : QAbstractButton(parent) {
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::TabFocus);
        setFont(uikit::font(uikit::FontRole::UiMedium));
        setFixedHeight(uikit::metric::controlHeight);
        setAttribute(Qt::WA_Hover);
    }

    QSize sizeHint() const override {
        return {fontMetrics().horizontalAdvance(text()) + uikit::metric::icon + uikit::metric::s8 + 2 * uikit::metric::s8,
                uikit::metric::controlHeight};
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        if (underMouse() || isDown()) {
            p.setPen(Qt::NoPen);
            p.setBrush(uikit::color(isDown() ? uikit::Token::PressTint : uikit::Token::HoverTint));
            p.drawRoundedRect(rect(), uikit::metric::radiusControl, uikit::metric::radiusControl);
        }
        if (uikit::hasKeyboardFocus(this)) {
            QColor ring = uikit::color(uikit::Token::Accent);
            ring.setAlphaF(uikit::metric::focusRingOpacity);
            const qreal in = uikit::metric::focusRingWidth / 2.0;
            p.setPen(QPen(ring, uikit::metric::focusRingWidth));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(rect()).adjusted(in, in, -in, -in), uikit::metric::radiusControl,
                              uikit::metric::radiusControl);
        }
        const QRect textRect = rect().adjusted(uikit::metric::s8, 0, -(uikit::metric::s8 + uikit::metric::icon + uikit::metric::s4), 0);
        p.setPen(uikit::color(uikit::Token::TextSecondary));
        p.drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft,
                   fontMetrics().elidedText(text(), Qt::ElideRight, textRect.width()));
        const QPixmap chevron = uikit::icons::pixmap(QStringLiteral("chevron-down"), uikit::metric::iconSmall,
                                                     uikit::color(uikit::Token::TextTertiary), devicePixelRatioF());
        p.drawPixmap(width() - uikit::metric::s8 - uikit::metric::iconSmall, (height() - uikit::metric::iconSmall) / 2, chevron);
    }
};
