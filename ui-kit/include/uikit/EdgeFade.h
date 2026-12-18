#pragma once

#include <QWidget>

#include "uikit/Theme.h"

class QAbstractScrollArea;
class QScrollBar;

namespace uikit {

// A soft fade at each edge with more content past it, the way macOS hints at a
// scroll its hidden scrollbars don't show. Sits over the viewport, takes no
// clicks, and follows the scroll as it moves.
class EdgeFade : public QWidget {
    Q_OBJECT
public:
    enum Edge { None = 0, Left = 1, Right = 2, Top = 4, Bottom = 8 };
    Q_DECLARE_FLAGS(Edges, Edge)

    // background is what the content sits on, so the fade melts into it. A
    // table's header row fades with it, across.
    static EdgeFade* install(QAbstractScrollArea* area, Token background,
                             Qt::Orientations directions = Qt::Horizontal | Qt::Vertical);

    Edges edges() const;  // where it fades right now
    // Edges something else already marks, like pinned columns with their own
    // shadow: no fade there, so the two don't stack.
    void setCovered(Edges edges);
    Edges covered() const { return covered_; }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;

private:
    EdgeFade(QWidget* surface, QScrollBar* horizontal, QScrollBar* vertical, Token background,
             Qt::Orientations directions);
    void follow();

    QWidget* surface_;
    QScrollBar* horizontal_;
    QScrollBar* vertical_;
    Token background_;
    Qt::Orientations directions_;
    Edges covered_;
};

Q_DECLARE_OPERATORS_FOR_FLAGS(EdgeFade::Edges)

}  // namespace uikit
