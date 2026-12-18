#include "CommandPalette.h"

#include <QApplication>
#include <QKeyEvent>
#include <QListWidget>
#include <QPainter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>

#include "Fuzzy.h"
#include "uikit/Icons.h"
#include "uikit/SearchField.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kVisibleRows = 8;
constexpr int kMaxResults = 200;
constexpr int kDetailPenalty = 40;    // a match in the schema or folder ranks below one in the name

constexpr int kIconRole = Qt::UserRole + 1;
constexpr int kDetailRole = Qt::UserRole + 2;
constexpr int kShortcutRole = Qt::UserRole + 3;
constexpr int kPositionsRole = Qt::UserRole + 4;
constexpr int kItemRole = Qt::UserRole + 5;

class PaletteDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override {
        return {0, metric::paletteRow};
    }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect.adjusted(metric::s4, 1, -metric::s4, -1);
        if (!index.data(kItemRole).isValid()) {  // "No matches"
            p->setFont(uikit::font(FontRole::Ui));
            p->setPen(uikit::color(Token::TextSecondary));
            p->drawText(r, Qt::AlignCenter, index.data(Qt::DisplayRole).toString());
            p->restore();
            return;
        }
        const bool selected = option.state & QStyle::State_Selected;
        if (selected) {
            p->setPen(Qt::NoPen);
            p->setBrush(uikit::color(Token::AccentSoft));
            p->drawRoundedRect(r, metric::radiusControl, metric::radiusControl);
        }

        const int x0 = r.left() + metric::s8;
        const QPixmap icon = uikit::icons::pixmap(index.data(kIconRole).toString(), metric::icon,
                                                  uikit::color(selected ? Token::TextPrimary : Token::TextSecondary),
                                                  p->device()->devicePixelRatioF());
        p->drawPixmap(x0, r.center().y() - metric::icon / 2 + 1, icon);

        // Shortcut on the right, then the title with matched letters in the accent.
        const QFont ui = uikit::font(FontRole::Ui);
        const QFont status = uikit::font(FontRole::Status);
        int right = r.right() - metric::s8;
        const QString shortcut = index.data(kShortcutRole).toString();
        if (!shortcut.isEmpty()) {
            p->setFont(status);
            p->setPen(uikit::color(Token::TextTertiary));
            const int w = QFontMetrics(status).horizontalAdvance(shortcut);
            p->drawText(QRect(right - w, r.top(), w, r.height()), Qt::AlignVCenter | Qt::AlignRight, shortcut);
            right -= w + metric::s16;
        }

        int x = x0 + metric::icon + metric::s8;
        const QString title = index.data(Qt::DisplayRole).toString();
        const QList<int> matched = index.data(kPositionsRole).value<QList<int>>();
        const QFontMetrics fm(ui);
        const QString shown = fm.elidedText(title, Qt::ElideRight, right - x);
        p->setFont(ui);
        for (int i = 0; i < shown.size(); ++i) {
            const bool hit = matched.contains(i) && shown == title;
            p->setPen(uikit::color(hit ? Token::Accent : Token::TextPrimary));
            p->drawText(QRect(x, r.top(), right - x, r.height()), Qt::AlignVCenter | Qt::AlignLeft, shown.mid(i, 1));
            x += fm.horizontalAdvance(shown.mid(i, 1));
        }
        const QString detail = index.data(kDetailRole).toString();
        if (!detail.isEmpty() && x + metric::s8 < right) {
            p->setFont(status);
            p->setPen(uikit::color(Token::TextSecondary));
            const int left = x + metric::s8;
            p->drawText(QRect(left, r.top(), right - left, r.height()), Qt::AlignVCenter | Qt::AlignLeft,
                        QFontMetrics(status).elidedText(detail, Qt::ElideRight, right - left));
        }
        p->restore();
    }
};

}  // namespace

CommandPalette::CommandPalette(QWidget* host)
    : FloatingPanel(host), field_(new uikit::SearchField), list_(new QListWidget) {
    setObjectName(QStringLiteral("CommandPalette"));
    setAccessibleName(tr("Command Palette"));

    auto* layout = new QVBoxLayout(card());
    layout->setContentsMargins(metric::s8, metric::s8, metric::s8, metric::s8);
    layout->setSpacing(metric::s8);
    field_->setParent(card());
    field_->setPlaceholderText(tr("Search tables, actions and queries"));
    field_->setAccessibleName(tr("Search"));
    field_->setMinimumWidth(0);
    field_->setMaximumWidth(QWIDGETSIZE_MAX);
    field_->installEventFilter(this);
    setFocusTarget(field_);
    list_->setParent(card());
    list_->setObjectName(QStringLiteral("PaletteList"));
    list_->setAccessibleName(tr("Results"));
    list_->setFrameShape(QFrame::NoFrame);
    list_->setItemDelegate(new PaletteDelegate(list_));
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    list_->setFocusPolicy(Qt::NoFocus);  // typing stays in the field
    list_->setUniformItemSizes(true);
    list_->viewport()->setAutoFillBackground(false);
    list_->setStyleSheet(QStringLiteral("QListWidget { background: transparent; }"));
    layout->addWidget(field_);
    layout->addWidget(list_);

    connect(field_, &QLineEdit::textChanged, this, [this] {
        waiting_ = false;  // the Enter was for what was typed then
        filter();
    });
    connect(list_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) { activate(list_->row(item)); });
    connect(this, &FloatingPanel::closed, this, [this] { waiting_ = false; });
}

int CommandPalette::resultCount() const {
    int count = 0;
    for (int i = 0; i < list_->count(); ++i)
        if (list_->item(i)->data(kItemRole).isValid()) ++count;
    return count;
}

QString CommandPalette::resultTitle(int row) const {
    QListWidgetItem* item = list_->item(row);
    return item && item->data(kItemRole).isValid() ? item->text() : QString();
}

void CommandPalette::open(const QList<Item>& items, bool listAll) {
    items_ = items;
    listAll_ = listAll;
    given_ = int(items.size());
    waiting_ = false;
    field_->blockSignals(true);
    field_->clear();
    field_->blockSignals(false);
    filter();
    showPanel();
    field_->setFocus();
}

void CommandPalette::addItems(const QList<Item>& items) {
    if (!isOpen()) return;
    items_ += items;
    filter();
}

void CommandPalette::replaceItems(const QList<Item>& items) {
    if (!isOpen()) return;
    items_ = items + items_.mid(given_);
    given_ = int(items.size());
    filter();
}

void CommandPalette::setLoading(bool loading) {
    loading_ = loading;
    if (!loading && waiting_) {
        waiting_ = false;
        if (resultCount() > 0) activate(list_->currentRow(), waitingNewTab_);
    }
}

void CommandPalette::activate(int row, bool newTab) {
    QListWidgetItem* item = list_->item(row);
    if (!item || !item->data(kItemRole).isValid()) {
        // Typed and Enter before the tables are in: it opens once they match.
        if (loading_ && !field_->text().trimmed().isEmpty()) {
            waiting_ = true;
            waitingNewTab_ = newTab;
        }
        return;
    }
    waiting_ = false;
    const Item& chosen = items_.value(item->data(kItemRole).toInt());
    const auto run = newTab && chosen.runInNewTab ? chosen.runInNewTab : chosen.run;
    close();
    if (run) run();
}

void CommandPalette::filter() {
    // ^ anchors to the start of a name and $ to its end; both ask for the whole name.
    QString text = field_->text().trimmed();
    const bool atStart = text.startsWith(QLatin1Char('^'));
    if (atStart) text.remove(0, 1);
    const bool atEnd = text.endsWith(QLatin1Char('$'));
    if (atEnd) text.chop(1);
    const bool anchored = atStart || atEnd;
    const auto anchorHolds = [&](const QString& title) {
        if (atStart && !title.startsWith(text, Qt::CaseInsensitive)) return false;
        if (atEnd && !title.endsWith(text, Qt::CaseInsensitive)) return false;
        return true;
    };
    struct Hit {
        int item;
        int score;
        QList<int> positions;
    };
    QList<Hit> hits;
    for (int i = 0; i < items_.size(); ++i) {
        const Item& item = items_[i];
        if (text.isEmpty()) {
            // Nothing typed: the app's features only, unless it's a short list to pick from.
            if (listAll_ || item.icon == u"zap") hits.append({i, 0, {}});
            continue;
        }
        if (anchored) {
            if (!anchorHolds(item.title)) continue;
            const qsizetype from = atStart ? 0 : item.title.size() - text.size();
            QList<int> positions;
            for (qsizetype c = 0; c < text.size(); ++c) positions.append(int(from + c));
            hits.append({i, 0, positions});
            continue;
        }
        if (const auto m = rowan::fuzzyMatch(text, item.title)) {
            hits.append({i, m->score, m->positions});
        } else if (!item.detail.isEmpty()) {
            if (const auto d = rowan::fuzzyMatch(text, item.detail + QLatin1Char(' ') + item.title))
                hits.append({i, d->score - kDetailPenalty, {}});
        }
    }
    // Equal scores: by group, then shorter names (a closer match) or, with
    // nothing typed, alphabetically.
    std::stable_sort(hits.begin(), hits.end(), [this, typed = !text.isEmpty()](const Hit& a, const Hit& b) {
        if (a.score != b.score) return a.score > b.score;
        const Item& x = items_[a.item];
        const Item& y = items_[b.item];
        if (x.group != y.group) return x.group < y.group;
        if (typed && x.title.size() != y.title.size()) return x.title.size() < y.title.size();
        return x.title.compare(y.title, Qt::CaseInsensitive) < 0;
    });
    if (hits.size() > kMaxResults) hits.resize(kMaxResults);

    // What's picked stays picked when more arrives, unless it's gone.
    QString picked;
    if (QListWidgetItem* row = list_->currentItem(); row && row->data(kItemRole).isValid() && list_->currentRow() > 0) {
        const Item& was = items_.value(row->data(kItemRole).toInt());
        picked = was.icon + QChar(0x1F) + was.title + QChar(0x1F) + was.detail;
    }
    list_->clear();
    for (const Hit& hit : hits) {
        const Item& item = items_[hit.item];
        auto* row = new QListWidgetItem(item.title, list_);
        row->setData(kIconRole, item.icon);
        row->setData(kDetailRole, item.detail);
        row->setData(kShortcutRole, item.shortcut);
        row->setData(kPositionsRole, QVariant::fromValue(hit.positions));
        row->setData(kItemRole, hit.item);
        row->setToolTip(item.detail.isEmpty() ? item.title : item.title + QStringLiteral(" · ") + item.detail);
    }
    if (hits.isEmpty()) {
        auto* none = new QListWidgetItem(tr("No matches"), list_);
        none->setFlags(Qt::NoItemFlags);
    } else {
        int current = 0;
        for (int i = 0; !picked.isEmpty() && i < hits.size(); ++i) {
            const Item& item = items_[hits[i].item];
            if (item.icon + QChar(0x1F) + item.title + QChar(0x1F) + item.detail == picked) current = i;
        }
        list_->setCurrentRow(current);
    }
    if (waiting_ && !hits.isEmpty()) {  // Enter was pressed for this
        waiting_ = false;
        QMetaObject::invokeMethod(this, [this, newTab = waitingNewTab_] {
            if (isOpen()) activate(list_->currentRow(), newTab);  // unless Esc came first
        },
                                  Qt::QueuedConnection);
    }
    list_->setFixedHeight(qMin(int(list_->count()), kVisibleRows) * metric::paletteRow);
    if (isOpen()) place();
}

void CommandPalette::step(int delta) {
    const int count = resultCount();
    if (!count) return;
    list_->setCurrentRow(qBound(0, list_->currentRow() + delta, count - 1));
}

bool CommandPalette::eventFilter(QObject* watched, QEvent* event) {
    // Ctrl+Enter, Ctrl+N and Ctrl+P are the panel's while it's open, before the window's
    // shortcuts on them (a new SQL editor, New Window, Open Anything) can take them.
    if (watched == field_ && event->type() == QEvent::ShortcutOverride) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->modifiers() == Qt::ControlModifier &&
            (key->key() == Qt::Key_N || key->key() == Qt::Key_P || key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter)) {
            event->accept();
            return true;
        }
    }
    if (watched == field_ && event->type() == QEvent::KeyPress) {
        const auto* key = static_cast<QKeyEvent*>(event);
        // Ctrl+N and Ctrl+P move like Down and Up; Ctrl+Enter opens in a new tab.
        if (key->modifiers() == Qt::ControlModifier) {
            switch (key->key()) {
            case Qt::Key_N: step(1); return true;
            case Qt::Key_P: step(-1); return true;
            case Qt::Key_Return:
            case Qt::Key_Enter: activate(list_->currentRow(), true); return true;
            default: break;
            }
        }
        switch (key->key()) {
        case Qt::Key_Down: step(1); return true;
        case Qt::Key_Up: step(-1); return true;
        case Qt::Key_PageDown: step(kVisibleRows); return true;
        case Qt::Key_PageUp: step(-kVisibleRows); return true;
        case Qt::Key_Return:
        case Qt::Key_Enter: activate(list_->currentRow()); return true;
        // Esc clears what's typed first, then closes.
        case Qt::Key_Escape:
            if (field_->text().isEmpty()) close();
            else field_->clear();
            return true;
        // Tab completes to the chosen name.
        case Qt::Key_Tab:
            if (QListWidgetItem* row = list_->currentItem(); row && row->data(kItemRole).isValid())
                field_->setText(row->text());
            return true;
        default: break;
        }
    }
    return FloatingPanel::eventFilter(watched, event);
}
