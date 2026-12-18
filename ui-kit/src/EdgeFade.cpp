#include "uikit/EdgeFade.h"

#include <QAbstractScrollArea>
#include <QHeaderView>
#include <QTableView>
#include <QEvent>
#include <QLinearGradient>
#include <QPainter>
#include <QScrollBar>

#include "uikit/Sidebar.h"

namespace uikit {

EdgeFade* EdgeFade::install(QAbstractScrollArea* area, Token background, Qt::Orientations directions) {
    auto* fade = new EdgeFade(area->viewport(), area->horizontalScrollBar(), area->verticalScrollBar(), background,
                              directions);
    // A table's header scrolls sideways with it, so it fades with it.
    if (auto* table = qobject_cast<QTableView*>(area); table && (directions & Qt::Horizontal))
        new EdgeFade(table->horizontalHeader()->viewport(), area->horizontalScrollBar(), nullptr, background, Qt::Horizontal);
    return fade;
}

EdgeFade::EdgeFade(QWidget* surface, QScrollBar* horizontal, QScrollBar* vertical, Token background,
                   Qt::Orientations directions)
    : QWidget(surface), surface_(surface), horizontal_(horizontal), vertical_(vertical), background_(background),
      directions_(directions) {
    setObjectName(QStringLiteral("EdgeFade"));
    setAttribute(Qt::WA_TransparentForMouseEvents);  // clicks and selection go through to the content
    setAttribute(Qt::WA_NoSystemBackground);
    setFocusPolicy(Qt::NoFocus);
    surface->installEventFilter(this);
    for (QScrollBar* bar : {horizontal, vertical}) {
        if (!bar) continue;
        // Scrolling moves the viewport's children with the content; this one stays put.
        connect(bar, &QScrollBar::valueChanged, this, &EdgeFade::follow);
        connect(bar, &QScrollBar::rangeChanged, this, &EdgeFade::follow);
    }
    connect(&Theme::instance(), &Theme::changed, this, qOverload<>(&QWidget::update));
    follow();
    raise();
    show();
}

// Over what the surface already holds; a cell editor opened later stacks above
// it, so text being typed is never faded.
void EdgeFade::follow() {
    setGeometry(surface_->rect());
    update();
}

void EdgeFade::setCovered(Edges edges) {
    if (edges == covered_) return;
    covered_ = edges;
    update();
}

EdgeFade::Edges EdgeFade::edges() const {
    Edges out;
    // Over a translucent sidebar there's no one color to melt into: any solid one shows
    // as a band over Mica, and its see-through tint would darken the edge. No fade there.
    for (const QWidget* w = parentWidget(); w; w = w->parentWidget())
        if (const auto* sidebar = qobject_cast<const Sidebar*>(w); sidebar && sidebar->isTranslucent()) return out;
    const QScrollBar* h = horizontal_;
    const QScrollBar* v = vertical_;
    if (h && (directions_ & Qt::Horizontal)) {
        if (h->value() > h->minimum()) out |= Left;
        if (h->value() < h->maximum()) out |= Right;
    }
    if (v && (directions_ & Qt::Vertical)) {
        if (v->value() > v->minimum()) out |= Top;
        if (v->value() < v->maximum()) out |= Bottom;
    }
    out &= ~covered_;
    return out;
}

bool EdgeFade::eventFilter(QObject* watched, QEvent* event) {
    if (watched == surface_ && event->type() == QEvent::Resize) follow();
    return QWidget::eventFilter(watched, event);
}

void EdgeFade::paintEvent(QPaintEvent*) {
    const Edges where = edges();
    if (!where) return;
    QPainter p(this);
    const QColor solid = color(background_);
    QColor clear = solid;
    clear.setAlpha(0);
    const int size = metric::fadeSize;
    const auto fade = [&](const QRect& band, QPointF from, QPointF to) {
        QLinearGradient gradient(from, to);
        gradient.setColorAt(0, solid);
        gradient.setColorAt(1, clear);
        p.fillRect(band, gradient);
    };
    const QRect r = rect();
    if (where & Left) fade(QRect(0, 0, size, r.height()), QPointF(0, 0), QPointF(size, 0));
    if (where & Right) fade(QRect(r.width() - size, 0, size, r.height()), QPointF(r.width(), 0), QPointF(r.width() - size, 0));
    if (where & Top) fade(QRect(0, 0, r.width(), size), QPointF(0, 0), QPointF(0, size));
    if (where & Bottom) fade(QRect(0, r.height() - size, r.width(), size), QPointF(0, r.height()), QPointF(0, r.height() - size));
}

}  // namespace uikit
