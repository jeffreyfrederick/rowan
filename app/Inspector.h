#pragma once

#include <QList>
#include <QUrl>
#include <QWidget>

#include "RowDetail.h"
#include "uikit/Theme.h"

class QLabel;
class QTimer;
class SqlEditor;

namespace uikit {
class EmptyState;
class IconButton;
}
class QTextBrowser;
class QUrl;
class QVariantAnimation;

// The selected row, one field under another, with room for long text and JSON.
// Sits at the right edge and slides open and shut (Ctrl+I).
class Inspector : public QWidget {
    Q_OBJECT
public:
    struct Field {
        QString name;
        QString type;   // empty when unknown, as for query results
        QString value;  // a null QString is SQL NULL
        bool boolean = false;
        bool muted = false;  // a stand-in like "—", drawn faint so it can't pass for a value
        QList<QUrl> links;   // one per line of value: that line is a link to it
    };

    explicit Inspector(QWidget* parent = nullptr);

    // code, when given, goes under the fields as highlighted SQL with a copy button,
    // the way Structure shows DDL.
    void setRow(const QString& title, const QList<Field>& fields, const QString& code = {},
                const QString& codeLabel = {});
    QString code() const;  // the SQL block's text, empty when there's none
    void copyCode();
    // Its empty state: an icon and one line saying what to pick.
    void showEmpty(const QString& icon, const QString& text);
    QString emptyText() const;
    // A table's row (or rows), editable: the row detail in place of the text.
    void setDetail(const QString& title, const QList<RowDetail::Field>& fields);
    RowDetail* detail() const { return detail_; }
    // Its width when open; dragging its edge sets it.
    int panelWidth() const { return panelWidth_; }
    void setPanelWidth(int width);
    bool showsDetail() const;
    QString title() const;
    int fieldCount() const;

    // Shown is the user's choice (Space, the Panels button); suppressed is the
    // view's, for pages with nothing to show here. It's open when shown and not suppressed.
    bool isShown() const { return shown_; }
    void setShown(bool shown, bool animate = true);
    bool isSuppressed() const { return suppressed_; }
    void setSuppressed(bool suppressed);

    QSize sizeHint() const override;

signals:
    void linkActivated(const QUrl& link);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void rebuild();
    void fitBody();
    void fitCode();
    void applyWidth(qreal progress);
    void slide(bool animate);

    QWidget* panel_;
    QLabel* title_;
    QTextBrowser* body_;
    RowDetail* detail_;
    uikit::EmptyState* empty_;
    QWidget* codeBox_;
    QLabel* codeLabel_;
    QLabel* copied_;
    uikit::IconButton* copy_;
    SqlEditor* code_;
    QTimer* copiedTimer_;
    QList<Field> fields_;
    QVariantAnimation* slide_;
    qreal progress_ = 0;
    bool shown_ = false;
    bool suppressed_ = false;
    int panelWidth_ = uikit::metric::inspectorWidth;
};
