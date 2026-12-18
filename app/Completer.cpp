#include "Completer.h"

#include <QEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QListView>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTextBlock>
#include <QVBoxLayout>

#include <utility>

#include "SqlEditor.h"
#include "VimMode.h"
#include "uikit/Icons.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using rowan::completion::Item;
using uikit::FontRole;
using uikit::Token;
namespace completion = rowan::completion;
namespace metric = uikit::metric;

namespace {

constexpr int kVisibleRows = 9;
constexpr int kMinWidth = 260;
constexpr int kMaxWidth = 520;
constexpr int kTypedToOpen = 2;  // identifier characters before it opens by itself
constexpr int kMaxHintLines = 3;
const QString kWhileTypingKey = QStringLiteral("editor/suggestWhileTyping");
const QString kKeywordCaseKey = QStringLiteral("editor/keywordCase");

constexpr int kIconRole = Qt::UserRole + 1;
constexpr int kDetailRole = Qt::UserRole + 2;
constexpr int kMatchedRole = Qt::UserRole + 3;

QString iconFor(Item::Kind kind) {
    switch (kind) {
    case Item::Kind::Keyword: return QStringLiteral("type");
    case Item::Kind::Schema: return QStringLiteral("folder");
    case Item::Kind::Table: return QStringLiteral("table-2");
    case Item::Kind::View: return QStringLiteral("eye");
    case Item::Kind::Column: return QStringLiteral("columns-2");
    case Item::Kind::Function: return QStringLiteral("square-function");
    case Item::Kind::Join: return QStringLiteral("key-round");
    case Item::Kind::Snippet: return QStringLiteral("code");
    case Item::Kind::Expansion: return QStringLiteral("columns-2");
    case Item::Kind::SavedQuery: return QStringLiteral("star");
    }
    return {};
}

bool isNameChar(QChar c) { return c.isLetterOrNumber() || c == u'_' || c == u'$' || c == u'"'; }

// Splits "a text, b numeric(10,2) DEFAULT 0" at its top-level commas.
QStringList splitArguments(const QString& arguments) {
    QStringList out;
    int depth = 0;
    int start = 0;
    for (int i = 0; i < arguments.size(); ++i) {
        if (arguments[i] == u'(') ++depth;
        else if (arguments[i] == u')') --depth;
        else if (arguments[i] == u',' && depth == 0) {
            out.append(arguments.mid(start, i - start).trimmed());
            start = i + 1;
        }
    }
    if (!arguments.trimmed().isEmpty()) out.append(arguments.mid(start).trimmed());
    return out;
}

class CompletionDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    QSize sizeHint(const QStyleOptionViewItem&, const QModelIndex&) const override { return {0, uikit::rowSidebar()}; }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        const QRect r = option.rect.adjusted(metric::s4, 0, -metric::s4, 0);
        const bool selected = option.state & QStyle::State_Selected;
        if (selected) {
            p->setPen(Qt::NoPen);
            p->setBrush(uikit::color(Token::AccentSoft));
            p->drawRoundedRect(r, metric::radiusControl, metric::radiusControl);
        }
        const int x0 = r.left() + metric::s8;
        p->drawPixmap(x0, r.center().y() - metric::iconSmall / 2 + 1,
                      uikit::icons::pixmap(index.data(kIconRole).toString(), metric::iconSmall,
                                           uikit::color(selected ? Token::TextPrimary : Token::TextSecondary),
                                           p->device()->devicePixelRatioF()));

        // The type on the right, dimmed; the name before it, matched letters in the accent.
        int right = r.right() - metric::s8;
        const QString detail = index.data(kDetailRole).toString();
        const QFont small = uikit::font(FontRole::Status);
        if (!detail.isEmpty()) {
            p->setFont(small);
            p->setPen(uikit::color(Token::TextTertiary));
            const QFontMetrics fm(small);
            const QString shown = fm.elidedText(detail, Qt::ElideRight, r.width() / 2);
            const int w = fm.horizontalAdvance(shown);
            p->drawText(QRect(right - w, r.top(), w, r.height()), Qt::AlignVCenter | Qt::AlignRight, shown);
            right -= w + metric::s12;
        }
        const QFont data = uikit::font(FontRole::Code);
        const QFontMetrics fm(data);
        const QString label = index.data(Qt::DisplayRole).toString();
        const QString shown = fm.elidedText(label, Qt::ElideRight, right - (x0 + metric::iconSmall + metric::s8));
        const QList<int> matched = shown == label ? index.data(kMatchedRole).value<QList<int>>() : QList<int>();
        p->setFont(data);
        int x = x0 + metric::iconSmall + metric::s8;
        for (int i = 0; i < shown.size(); ++i) {
            p->setPen(uikit::color(matched.contains(i) ? Token::Accent : Token::TextPrimary));
            const QString ch = shown.mid(i, 1);
            // Already elided to fit; a glyph's own box mustn't clip it, the ellipsis least of all.
            p->drawText(QRect(x, r.top(), right - x, r.height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextDontClip, ch);
            x += fm.horizontalAdvance(ch);
        }
        p->restore();
    }
};

}  // namespace

// The list, floating over the window below the word being typed.
class CompletionPopup : public QWidget {
public:
    explicit CompletionPopup(QWidget* host) : QWidget(host), list_(new QListView(this)), model_(new QStandardItemModel(this)) {
        setObjectName(QStringLiteral("CompletionPopup"));
        setAccessibleName(QObject::tr("Suggestions"));
        list_->setModel(model_);
        list_->setItemDelegate(new CompletionDelegate(list_));
        list_->setFocusPolicy(Qt::NoFocus);  // typing stays in the editor
        list_->setFrameShape(QFrame::NoFrame);
        list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_->setUniformItemSizes(true);
        list_->setEditTriggers(QAbstractItemView::NoEditTriggers);
        list_->viewport()->setAutoFillBackground(false);
        list_->setStyleSheet(QStringLiteral("QListView { background: transparent; }"));
        auto* layout = new QVBoxLayout(this);
        const int m = metric::popupShadow;
        layout->setContentsMargins(m, m + metric::s4, m, m + metric::s4);
        layout->addWidget(list_);
        hide();
    }

    QListView* list() const { return list_; }
    QStandardItemModel* model() const { return model_; }

    void setItems(const QList<Item>& items) {
        model_->clear();
        int widest = 0;
        const QFontMetrics data(uikit::font(FontRole::Code));
        const QFontMetrics small(uikit::font(FontRole::Status));
        for (const Item& item : items) {
            auto* row = new QStandardItem(item.label);
            row->setData(iconFor(item.kind), kIconRole);
            row->setData(item.detail, kDetailRole);
            row->setData(QVariant::fromValue(item.matched), kMatchedRole);
            row->setToolTip(item.detail.isEmpty() ? item.label : item.label + QStringLiteral("  ") + item.detail);
            model_->appendRow(row);
            widest = qMax(widest, data.horizontalAdvance(item.label) + small.horizontalAdvance(item.detail));
        }
        const int rows = qMin(int(items.size()), kVisibleRows);
        // A list longer than it shows gets a scrollbar, which takes from the names' room.
        const int scrollbar = items.size() > kVisibleRows ? list_->verticalScrollBar()->sizeHint().width() : 0;
        const int chrome = 2 * metric::popupShadow + 2 * metric::s4 + metric::iconSmall + 3 * metric::s8 + metric::s12 + scrollbar;
        resize(qBound(kMinWidth, widest + chrome, kMaxWidth),
               rows * uikit::rowSidebar() + 2 * (metric::popupShadow + metric::s4));
        list_->setCurrentIndex(model_->index(0, 0));
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF body = QRectF(rect()).adjusted(metric::popupShadow, metric::popupShadow, -metric::popupShadow,
                                                    -metric::popupShadow);
        uikit::paintSoftShadow(&p, body, metric::radiusPopover);
        p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
        p.setBrush(uikit::color(Token::BgElevated));
        p.drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), metric::radiusPopover, metric::radiusPopover);
    }

private:
    QListView* list_;
    QStandardItemModel* model_;
};

// The arguments of the call being typed, the current one in bold.
class SignatureHint : public QWidget {
public:
    explicit SignatureHint(QWidget* host) : QWidget(host), label_(new QLabel(this)) {
        setObjectName(QStringLiteral("SignatureHint"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        label_->setTextFormat(Qt::RichText);
        label_->setFont(uikit::font(FontRole::Code));
        auto* layout = new QVBoxLayout(this);
        const int m = metric::popupShadow;
        layout->setContentsMargins(m + metric::s8, m + metric::s4, m + metric::s8, m + metric::s4);
        layout->addWidget(label_);
        hide();
    }

    QString text() const { return isVisible() ? label_->text() : QString(); }

    void show(const QStringList& lines) {
        label_->setText(lines.join(QStringLiteral("<br>")));
        adjustSize();
        QWidget::show();
        raise();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF body = QRectF(rect()).adjusted(metric::popupShadow, metric::popupShadow, -metric::popupShadow,
                                                    -metric::popupShadow);
        uikit::paintSoftShadow(&p, body, metric::radiusControl);
        p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
        p.setBrush(uikit::color(Token::BgElevated));
        p.drawRoundedRect(body.adjusted(0.5, 0.5, -0.5, -0.5), metric::radiusControl, metric::radiusControl);
    }

private:
    QLabel* label_;
};

CompletionOptions::CompletionOptions()
    : suggestWhileTyping_(QSettings().value(kWhileTypingKey, true).toBool()),
      keywordCase_(completion::KeywordCase(QSettings().value(kKeywordCaseKey, 0).toInt())) {}

CompletionOptions& CompletionOptions::instance() {
    static CompletionOptions options;
    return options;
}

void CompletionOptions::setSuggestWhileTyping(bool on) {
    suggestWhileTyping_ = on;
    QSettings().setValue(kWhileTypingKey, on);
}

void CompletionOptions::setKeywordCase(completion::KeywordCase keywordCase) {
    keywordCase_ = keywordCase;
    QSettings().setValue(kKeywordCaseKey, int(keywordCase));
}

void CompletionSource::noteStatement(const QString& sql) {
    const QHash<QString, int> counts = completion::countNames({sql});
    for (auto it = counts.begin(); it != counts.end(); ++it) usage_[it.key()] += it.value();
}

Completer::Completer(SqlEditor* editor, CompletionSource* source)
    : QObject(editor), editor_(editor), source_(source),
      popup_(new CompletionPopup(editor->window())), hint_(new SignatureHint(editor->window())) {
    editor_->installEventFilter(this);
    connect(editor_, &QPlainTextEdit::textChanged, this, &Completer::onTextChanged);
    connect(editor_, &QPlainTextEdit::cursorPositionChanged, this, [this] {
        if (editor_->replayingExtraCaret()) return;
        // Moving off the word being completed closes the list.
        if (isOpen() && source_ && source_->catalog()) {
            const auto now = analyzeHere();
            if (now.replaceFrom != context_.replaceFrom || now.want != context_.want) close();
        }
        updateHint();
    });
    connect(editor_->verticalScrollBar(), &QScrollBar::valueChanged, this, [this] {
        if (isOpen()) place();
        updateHint();
    });
    connect(popup_->list(), &QListView::clicked, this, [this](const QModelIndex& index) {
        popup_->list()->setCurrentIndex(index);
        accept();
    });
    // Built for the window it was made in; a tab moved elsewhere gets a new one.
    connect(editor_, &QObject::destroyed, popup_, &QObject::deleteLater);
    connect(editor_, &QObject::destroyed, hint_, &QObject::deleteLater);
}

Completer::~Completer() = default;

// The context at the caret, read from its statement's lines rather than the whole
// script, so a long script costs no more per key than a short one.
completion::Context Completer::analyzeHere() const {
    const int position = editor_->textCursor().position();
    const SqlEditor::Excerpt excerpt = editor_->excerptAround(position);
    completion::Context context = completion::analyze(excerpt.text, position - excerpt.offset, *source_->catalog(), searchPath_);
    context.replaceFrom += excerpt.offset;
    context.replaceTo += excerpt.offset;
    return context;
}

bool Completer::isOpen() const { return popup_->isVisible(); }
int Completer::count() const { return int(items_.size()); }
QString Completer::labelAt(int row) const { return items_.value(row).label; }
QString Completer::detailAt(int row) const { return items_.value(row).detail; }
int Completer::currentRow() const { return popup_->list()->currentIndex().row(); }
QString Completer::hint() const { return hint_->text(); }

void Completer::open() {
    forced_ = true;
    offered_ = false;
    refresh(true);
}

void Completer::offer() {
    open();
    offered_ = true;
}

void Completer::close() {
    const bool wasOpen = popup_->isVisible();
    popup_->hide();
    forced_ = false;
    offered_ = false;
    items_.clear();
    if (wasOpen) updateHint();
}

bool Completer::eventFilter(QObject* watched, QEvent* event) {
    if (watched != editor_) return false;
    if (event->type() == QEvent::FocusOut) {
        close();
        hint_->hide();
        return false;
    }
    // While the list is open, Ctrl+N and Ctrl+P are its, not New Window's or Open Anything's.
    if (event->type() == QEvent::ShortcutOverride && isOpen()) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if (key->modifiers() == Qt::ControlModifier && (key->key() == Qt::Key_N || key->key() == Qt::Key_P)) {
            event->accept();
            return true;
        }
    }
    if (event->type() != QEvent::KeyPress) return false;
    auto* key = static_cast<QKeyEvent*>(event);
    const bool plain = !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier));
    if (key->key() == Qt::Key_Space && (key->modifiers() & Qt::ControlModifier)) {
        open();
        return true;
    }
    // Ctrl+N and Ctrl+P move through the list too, as Down and Up.
    if (isOpen() && key->modifiers() == Qt::ControlModifier && (key->key() == Qt::Key_N || key->key() == Qt::Key_P)) {
        const int rows = int(items_.size());
        const int to = key->key() == Qt::Key_N ? qMin(currentRow() + 1, rows - 1) : qMax(currentRow() - 1, 0);
        popup_->list()->setCurrentIndex(popup_->model()->index(to, 0));
        return true;
    }
    if (isOpen() && plain) {
        QListView* list = popup_->list();
        const int rows = int(items_.size());
        switch (key->key()) {
        case Qt::Key_Down: list->setCurrentIndex(popup_->model()->index(qMin(currentRow() + 1, rows - 1), 0)); return true;
        case Qt::Key_Up: list->setCurrentIndex(popup_->model()->index(qMax(currentRow() - 1, 0), 0)); return true;
        case Qt::Key_PageDown:
            list->setCurrentIndex(popup_->model()->index(qMin(currentRow() + kVisibleRows, rows - 1), 0));
            return true;
        case Qt::Key_PageUp:
            list->setCurrentIndex(popup_->model()->index(qMax(currentRow() - kVisibleRows, 0), 0));
            return true;
        case Qt::Key_Tab:
            // A list that offered itself always takes Tab; otherwise the setting says.
            if (!offered_ && EditorOptions::instance().completeKey() == EditorOptions::CompleteKey::Enter) {
                close();
                return false;
            }
            accept();
            return true;
        case Qt::Key_Return:
        case Qt::Key_Enter:
            // A list that offered itself (after *, or after a JOIN) mustn't take the
            // new line the user was typing; Tab takes it instead.
            if (offered_ || EditorOptions::instance().completeKey() == EditorOptions::CompleteKey::Tab) {
                close();
                return false;
            }
            accept();
            return true;
        case Qt::Key_Escape:
            close();
            return !editor_->vim()->isEnabled();  // in Vim, the same Esc leaves Insert, as in VS Code's
        default: break;
        }
    }
    if (key->key() == Qt::Key_Escape && hint_->isVisible()) {
        hint_->hide();
        return true;
    }
    typed_ = key->text();
    return false;
}

// Runs after the key's edit has landed, so the context sees the new text.
void Completer::onTextChanged() {
    if (editor_->replayingExtraCaret()) return;  // the main caret's turn comes last
    if (editor_->vim()->isEnabled() && editor_->vim()->mode() != VimMode::Mode::Insert) {
        typed_.clear();
        close();
        return;
    }
    const QString typed = std::exchange(typed_, QString());
    if (!source_ || !source_->catalog()) return;
    if (isOpen()) {
        // Still on a name: narrow the list. Typed past it: close.
        if (typed.size() == 1 && !isNameChar(typed[0]) && typed[0] != u'\b' && typed[0] != u'.') {
            close();
        } else {
            offered_ = false;  // typing into it makes it an ordinary list again
            refresh(forced_);
        }
        return;
    }
    if (typed.size() != 1 || !CompletionOptions::instance().suggestWhileTyping()) return;
    const QChar c = typed[0];
    // A large script opens the list only when asked: Ctrl+Space, or a dot.
    if (editor_->isLarge() && c != u'.') return;
    // JOIN customers c, then a space: a foreign key can write the ON for you.
    if (c == u' ') {
        const auto context = analyzeHere();
        if (context.joined && !context.afterOn) {
            const auto items = completion::suggest(*source_->catalog(), context, source_->usage(),
                                                   CompletionOptions::instance().keywordCase(), 1);
            if (!items.isEmpty() && items[0].kind == Item::Kind::Join) offer();
        }
        return;
    }
    // SELECT *: the columns it stands for, one Tab away.
    if (c == u'*') {
        if (analyzeHere().star) offer();
        return;
    }
    if (c == u'.') {
        refresh(true);
        forced_ = false;
        return;
    }
    if (!isNameChar(c)) return;
    const auto context = analyzeHere();
    if (context.prefix.size() >= kTypedToOpen || (context.quoted && !context.prefix.isEmpty())) refresh(false);
}

void Completer::refresh(bool forced) {
    if (!source_ || !source_->catalog()) {
        close();
        return;
    }
    const auto& catalog = *source_->catalog();
    context_ = analyzeHere();
    // Nothing typed and not asked for: nothing to narrow, so stay out of the way.
    if (context_.prefix.isEmpty() && !context_.afterDot && !forced) {
        close();
        return;
    }
    items_ = completion::suggest(catalog, context_, source_->usage(), CompletionOptions::instance().keywordCase());
    // Saved queries under the keywords given them, first.
    if (!context_.prefix.isEmpty() && !context_.afterDot && !context_.quoted) {
        QList<Item> saved;
        for (const CompletionSource::KeywordQuery& q : source_->keywordQueries()) {
            if (!q.keyword.startsWith(context_.prefix, Qt::CaseInsensitive)) continue;
            Item item{Item::Kind::SavedQuery, q.keyword, q.name, q.sql};
            for (int i = 0; i < context_.prefix.size(); ++i) item.matched.append(i);
            // The keyword typed in full leads.
            if (q.keyword.compare(context_.prefix, Qt::CaseInsensitive) == 0) saved.prepend(item);
            else saved.append(item);
        }
        items_ = saved + items_;
    }
    // A name already typed in full is done; offering it back is noise.
    if (items_.size() == 1 && items_[0].insert == editor_->textBetween(context_.replaceFrom, context_.replaceTo))
        items_.clear();
    if (items_.isEmpty()) {
        close();
        return;
    }
    popup_->setItems(items_);
    place();
    hint_->hide();  // they'd overlap; the hint comes back when the list goes
    popup_->show();
    popup_->raise();
}

void Completer::place() {
    QWidget* host = popup_->parentWidget();
    QTextCursor at = editor_->textCursor();
    at.setPosition(context_.replaceFrom);
    const QRect line = editor_->cursorRect(at);
    const QPoint below = editor_->viewport()->mapTo(host, line.bottomLeft());
    const QPoint above = editor_->viewport()->mapTo(host, line.topLeft());
    const int indent = metric::popupShadow + metric::s4 + metric::s8 + metric::iconSmall + metric::s8;  // names line up with the text
    int x = qBound(0, below.x() - indent, qMax(0, host->width() - popup_->width()));
    int y = below.y() - metric::popupShadow + metric::s4;
    if (y + popup_->height() > host->height()) {  // no room below: open upward, if there's more room there
        const int up = above.y() - popup_->height() + metric::popupShadow - metric::s4;
        if (up >= 0 || above.y() > host->height() - below.y()) y = up;
    }
    // Either way it stays inside the window.
    y = qBound(0, y, qMax(0, host->height() - popup_->height()));
    popup_->move(x, y);
}

void Completer::accept() {
    const int row = currentRow();
    if (row < 0 || row >= items_.size() || !source_ || !source_->catalog()) return;
    const Item item = items_[row];
    const auto context = analyzeHere();
    QString insert = item.insert;
    int back = item.cursorBack;
    // A call that already has its parentheses keeps them; the cursor goes inside.
    const bool hasParens = editor_->textBetween(context.replaceTo, context.replaceTo + 1) == u"(";
    if (item.kind == Item::Kind::Function && hasParens) {
        insert.chop(2);
        back = 0;
    }
    QTextCursor cursor = editor_->textCursor();
    const int caret = cursor.position();
    const QString replaced = editor_->textBetween(context.replaceFrom, context.replaceTo);
    cursor.beginEditBlock();
    // Set first, so edits at the other carets before it move it along.
    cursor.setPosition(context.replaceFrom);
    cursor.setPosition(context.replaceTo, QTextCursor::KeepAnchor);
    // The other carets typed the same; each gets the same word, where it has it.
    QList<QTextCursor> others = editor_->extraCarets();
    for (QTextCursor& other : others) {
        QTextCursor at(editor_->document());
        const int from = other.position() - (caret - context.replaceFrom);
        const int to = other.position() + (context.replaceTo - caret);
        if (from < 0 || to > editor_->document()->characterCount() - 1) continue;
        at.setPosition(from);
        at.setPosition(to, QTextCursor::KeepAnchor);
        if (at.selectedText() != replaced) continue;
        at.insertText(insert);
        if (hasParens && item.kind == Item::Kind::Function) at.movePosition(QTextCursor::Right);
        else at.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, back);
        other = at;
    }
    cursor.insertText(insert);
    cursor.endEditBlock();
    editor_->setExtraCarets(others);
    if (hasParens && item.kind == Item::Kind::Function) cursor.movePosition(QTextCursor::Right);
    else cursor.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, back);
    close();
    editor_->setTextCursor(cursor);
    source_->noteName(item.label);
    updateHint();
}

void Completer::updateHint() {
    // Leaving the editor hides it (see FocusOut); a hidden tab never shows one.
    if (!source_ || !source_->catalog() || !editor_->isVisible()) {
        hint_->hide();
        return;
    }
    const int position = editor_->textCursor().position();
    const SqlEditor::Excerpt excerpt = editor_->excerptAround(position);
    const auto call = completion::callAt(excerpt.text, position - excerpt.offset);
    if (!call) {
        hint_->hide();
        return;
    }
    QStringList lines;
    for (const rowan::CatalogFunction& f : source_->catalog()->functions) {
        if (f.name.compare(call->function, Qt::CaseInsensitive) != 0) continue;
        const QStringList arguments = splitArguments(f.arguments);
        QStringList parts;
        for (int i = 0; i < arguments.size(); ++i) {
            const QString escaped = arguments[i].toHtmlEscaped();
            parts.append(i == call->argument ? QStringLiteral("<b>%1</b>").arg(escaped) : escaped);
        }
        const QString colour = uikit::color(Token::TextSecondary).name();
        lines.append(QStringLiteral("%1(%2) <span style='color:%3'>→ %4</span>")
                         .arg(f.name.toHtmlEscaped(), parts.join(QStringLiteral(", ")), colour, f.result.toHtmlEscaped()));
        if (lines.size() == kMaxHintLines) break;
    }
    if (lines.isEmpty() || isOpen()) {
        hint_->hide();
        return;
    }
    hint_->show(lines);
    QWidget* host = hint_->parentWidget();
    const QRect line = editor_->cursorRect();
    const QPoint top = editor_->viewport()->mapTo(host, line.topLeft());
    const int x = qBound(0, top.x() - metric::popupShadow - metric::s8, qMax(0, host->width() - hint_->width()));
    // Above the line, as long as that stays over the editor; on the first lines, below it.
    const int editorTop = editor_->viewport()->mapTo(host, QPoint(0, 0)).y();
    int y = top.y() - hint_->height() + metric::popupShadow - metric::s4;
    if (y + metric::popupShadow < editorTop)
        y = editor_->viewport()->mapTo(host, line.bottomLeft()).y() - metric::popupShadow + metric::s4;
    hint_->move(x, y);
}
