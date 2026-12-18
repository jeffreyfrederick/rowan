#pragma once

#include <QDir>
#include <QLineEdit>
#include <QPainter>
#include <QStyle>
#include <QStyleOptionFrame>

// A file's path, elided in the middle while it doesn't fit and isn't being edited,
// so both the folder's start and the file's name show; the whole of it on hover.
class PathField : public QLineEdit {
public:
    explicit PathField(QWidget* parent) : QLineEdit(parent) {
        connect(this, &QLineEdit::textChanged, this, [this](const QString& text) { setToolTip(QDir::toNativeSeparators(text)); });
    }
    // What it shows: the path, or the path elided when it's too long.
    QString shownText() const {
        if (hasFocus() || text().isEmpty()) return text();
        return fontMetrics().elidedText(text(), Qt::ElideMiddle, textArea().width());
    }

protected:
    void paintEvent(QPaintEvent* event) override {
        if (shownText() == text()) {
            QLineEdit::paintEvent(event);
            return;
        }
        QPainter p(this);
        QStyleOptionFrame option;
        initStyleOption(&option);
        style()->drawPrimitive(QStyle::PE_PanelLineEdit, &option, &p, this);
        p.setPen(palette().color(QPalette::Text));
        p.drawText(textArea(), Qt::AlignVCenter | Qt::AlignLeft, shownText());
    }

private:
    QRect textArea() const {
        QStyleOptionFrame option;
        initStyleOption(&option);
        constexpr int kTextInset = 2;  // QLineEdit's own gap between its frame and the text
        QRect area = style()->subElementRect(QStyle::SE_LineEditContents, &option, this).marginsRemoved(textMargins());
        area.adjust(kTextInset, 0, -kTextInset, 0);
        // The clear button takes the right end when it shows.
        if (isClearButtonEnabled() && !text().isEmpty()) area.setRight(area.right() - height());
        return area;
    }
};
