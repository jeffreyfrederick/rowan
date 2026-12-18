#include "RowDetail.h"

#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QResizeEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextLayout>
#include <QVBoxLayout>

#include "Fuzzy.h"
#include "GridDelegate.h"
#include "Types.h"
#include "uikit/IconButton.h"
#include "uikit/SearchField.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kMaxLines = 8;           // taller values scroll inside their editor
constexpr int kShortValue = 80;        // Enter commits values up to this long; longer ones take newlines
constexpr qint64 kMaxFileBytes = 64 * 1024 * 1024;

}  // namespace

FieldEditor::FieldEditor(QWidget* parent) : QPlainTextEdit(parent) {
    setObjectName(QStringLiteral("FieldEditor"));
    setFont(uikit::font(FontRole::Data));
    setTabChangesFocus(true);
    setLineWrapMode(QPlainTextEdit::WidgetWidth);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    document()->setDocumentMargin(metric::s4);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);  // until a value outgrows its lines
    connect(this, &QPlainTextEdit::textChanged, this, [this] {
        changed_ = toPlainText() != original_;
        fitHeight();
    });
}

void FieldEditor::setValue(const QString& text, const QString& placeholder, bool null) {
    original_ = text;
    null_ = null;
    blockSignals(true);
    setPlainText(text);
    blockSignals(false);
    setPlaceholderText(null ? QString() : placeholder);
    changed_ = false;
    fitHeight();
    viewport()->update();
}

void FieldEditor::setSingleLine(bool single) {
    const auto mode = single ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth;
    if (lineWrapMode() == mode) return;
    setLineWrapMode(mode);
    fitHeight();
}

QSize FieldEditor::sizeHint() const { return {QPlainTextEdit::sizeHint().width(), height()}; }

void FieldEditor::fitHeight() {
    const QFontMetrics metrics(font());
    // Lines as they wrap at this width, counted here: the editor lays out lazily,
    // so its own count lags a new value.
    const qreal room = viewport()->width() - 2 * document()->documentMargin();
    QTextOption wrap;
    wrap.setWrapMode(lineWrapMode() == QPlainTextEdit::NoWrap ? QTextOption::NoWrap : QTextOption::WrapAtWordBoundaryOrAnywhere);
    int lines = 0;
    for (QTextBlock block = document()->begin(); block.isValid(); block = block.next()) {
        QTextLayout layout(block.text(), font());
        layout.setTextOption(wrap);
        layout.beginLayout();
        int count = 0;
        while (room > 0) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(room);
            ++count;
        }
        layout.endLayout();
        lines += qMax(1, count);
    }
    // Past its lines a value scrolls; short of them it never shows a scrollbar.
    setVerticalScrollBarPolicy(lines > kMaxLines ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    lines = qBound(1, lines, kMaxLines);
    setFixedHeight(oneLineHeight() + (lines - 1) * metrics.lineSpacing());
}

// A one-line field's height; the menu button is as tall as that, inside the border.
int FieldEditor::oneLineHeight() const {
    const int frame = 2 * (frameWidth() + int(document()->documentMargin()));
    return QFontMetrics(font()).lineSpacing() + frame + metric::hairline;  // rounding never cuts the last line
}

void FieldEditor::setMenu(std::function<void(QMenu*)> fill, QBoxLayout* header, QWidget* hoverArea) {
    fill_ = std::move(fill);
    header_ = header;
    if (hoverArea_ != hoverArea) {
        if (hoverArea_) hoverArea_->removeEventFilter(this);
        hoverArea_ = hoverArea;
        if (hoverArea_) {
            hoverArea_->setAttribute(Qt::WA_Hover);
            hoverArea_->installEventFilter(this);
        }
    }
    if (!menuButton_) {
        menuButton_ = new uikit::IconButton(QStringLiteral("ellipsis"), tr("Set Value (Alt+Enter)"), this);
        menuButton_->setObjectName(QStringLiteral("FieldMenu"));
        menuButton_->setCursor(Qt::ArrowCursor);
        menuButton_->setFocusPolicy(Qt::NoFocus);  // Alt+Enter from the field opens it, as in the grid
        // Hidden, it keeps its room, so the name's row doesn't jump as it comes and goes.
        QSizePolicy policy = menuButton_->sizePolicy();
        policy.setRetainSizeWhenHidden(true);
        menuButton_->setSizePolicy(policy);
        connect(menuButton_, &uikit::IconButton::clicked, this, &FieldEditor::openMenu);
    }
    placeButton();
}

void FieldEditor::openMenu() {
    if (!fill_) return;
    QMenu menu(this);
    fill_(&menu);
    if (menu.isEmpty()) return;
    // Under the field, its right edges lined up.
    menu.adjustSize();
    const int shadow = metric::popupShadow;
    menuOpen_ = true;
    updateButton();
    menu.exec(mapToGlobal(QPoint(width() - menu.sizeHint().width() + 2 * shadow, height())));
    menuOpen_ = false;
    updateButton();
}

void FieldEditor::setChoice(bool choice) {
    if (choice == choice_) return;
    choice_ = choice;
    placeButton();
}

// A choice's chevron is a square the full height of one line, flush against the
// border's right edge and top, with the text stopping short of it. Any other
// field's ⋯ sits at the end of its name's row instead, so the field reads as text.
void FieldEditor::placeButton() {
    if (!menuButton_) return;
    const int side = oneLineHeight() - 2 * frameWidth();
    menuButton_->setCompact(side, metric::iconSmall);
    if (choice_ || !header_) {
        if (header_) header_->removeWidget(menuButton_);
        if (menuButton_->parentWidget() != this) menuButton_->setParent(this);
        menuButton_->setIcon(QStringLiteral("chevron-down"), tr("Choose a Value (Alt+Enter)"));
        menuButton_->move(width() - frameWidth() - side, frameWidth());
        setViewportMargins(0, 0, side, 0);
    } else {
        if (header_->indexOf(menuButton_) < 0) header_->addWidget(menuButton_);
        menuButton_->setIcon(QStringLiteral("ellipsis"), tr("Set Value (Alt+Enter)"));
        setViewportMargins(0, 0, 0, 0);
    }
    updateButton();
}

void FieldEditor::updateButton() {
    if (!menuButton_) return;
    const bool hovered = hoverArea_ && hoverArea_->underMouse();
    menuButton_->setVisible(choice_ || !header_ || menuOpen_ || hasFocus() || hovered);
}

bool FieldEditor::eventFilter(QObject* watched, QEvent* event) {
    if (watched == hoverArea_ && (event->type() == QEvent::Enter || event->type() == QEvent::Leave ||
                                  event->type() == QEvent::HoverEnter || event->type() == QEvent::HoverLeave))
        updateButton();
    return QPlainTextEdit::eventFilter(watched, event);
}

// NULL in the grid's pill, where the text would start, until something is typed.
void FieldEditor::paintEvent(QPaintEvent* event) {
    QPlainTextEdit::paintEvent(event);
    if (!showsNull()) return;
    QPainter p(viewport());
    const int margin = int(document()->documentMargin());
    const QPointF origin = contentOffset();
    const QRect line(int(origin.x()) + margin, int(origin.y()) + margin, viewport()->width() - 2 * margin,
                     QFontMetrics(font()).lineSpacing());
    GridDelegate::paintNullPill(&p, line, Qt::AlignLeft);
}

// Wrapping depends on the width, so a new width can mean a new height.
void FieldEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    placeButton();
    if (event->size().width() != event->oldSize().width()) fitHeight();
}

// The value menu's keys are the field's, before a window shortcut on them.
bool FieldEditor::event(QEvent* event) {
    if (event->type() == QEvent::ShortcutOverride && fill_) {
        const auto* key = static_cast<QKeyEvent*>(event);
        if ((key->modifiers() & ~Qt::KeypadModifier) == Qt::AltModifier &&
            (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter || key->key() == Qt::Key_Down)) {
            event->accept();
            return true;
        }
    }
    return QPlainTextEdit::event(event);
}

void FieldEditor::keyPressEvent(QKeyEvent* event) {
    // Alt+Enter, as in the grid, or Alt+Down, as on a pop-up: the value menu.
    const bool alt = (event->modifiers() & ~Qt::KeypadModifier) == Qt::AltModifier;
    if (alt && fill_ && (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Down)) {
        openMenu();
        return;
    }
    if (event->key() == Qt::Key_Escape && changed_) {
        setValue(original_, placeholderText(), null_);
        return;
    }
    const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    // Short values take Enter as done; long ones as a newline, with Ctrl+Enter as done.
    if (enter && (event->modifiers() & Qt::ControlModifier ||
                  (!(event->modifiers() & Qt::ShiftModifier) && toPlainText().size() <= kShortValue &&
                   !toPlainText().contains(QLatin1Char('\n'))))) {
        emit committed();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

void FieldEditor::focusInEvent(QFocusEvent* event) {
    QPlainTextEdit::focusInEvent(event);
    updateButton();
}

void FieldEditor::focusOutEvent(QFocusEvent* event) {
    QPlainTextEdit::focusOutEvent(event);
    updateButton();
    if (changed_) emit committed();
}

RowDetail::RowDetail(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("RowDetail"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(metric::s8);
    search_ = new uikit::SearchField(this);
    search_->setObjectName(QStringLiteral("FieldSearch"));
    search_->setPlaceholderText(tr("Search for field…"));
    search_->setMinimumWidth(0);
    search_->setMaximumWidth(QWIDGETSIZE_MAX);
    scroll_ = new QScrollArea(this);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setWidgetResizable(true);
    scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    // The sidebar shows through, as it does under the inspector's text.
    scroll_->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
    scroll_->viewport()->setAutoFillBackground(false);
    list_ = new QWidget(scroll_);
    list_->setObjectName(QStringLiteral("RowDetailList"));
    list_->setAttribute(Qt::WA_TranslucentBackground);
    list_->setAutoFillBackground(false);
    listLayout_ = new QVBoxLayout(list_);
    listLayout_->setContentsMargins(0, metric::s4, metric::s8, metric::s12);
    listLayout_->setSpacing(metric::s16);
    none_ = new QLabel(tr("No fields match"), list_);
    none_->setProperty("role", "secondary");
    none_->hide();
    listLayout_->addWidget(none_);
    listLayout_->addStretch();
    scroll_->setWidget(list_);
    list_->setAutoFillBackground(false);  // setWidget turns it on
    // The same right edge as the fields under it.
    auto* searchRow = new QHBoxLayout;
    searchRow->setContentsMargins(0, 0, metric::s8, 0);
    searchRow->addWidget(search_);
    layout->addLayout(searchRow);
    layout->addWidget(scroll_, 1);
    connect(search_, &QLineEdit::textChanged, this, &RowDetail::filter);
    // The labels carry their colors in their text; a new theme redraws them.
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, [this] { setFields(fields_); });
}

// Typing that hasn't been committed yet.
bool RowDetail::isEditing() const {
    for (const Row& row : rows_)
        if (row.editor->hasFocus() && row.editor->isChanged()) return true;
    return false;
}

FieldEditor* RowDetail::editor(int field) const { return field >= 0 && field < rows_.size() ? rows_[field].editor : nullptr; }

bool RowDetail::isFieldShown(int field) const { return field >= 0 && field < rows_.size() && !rows_[field].widget->isHidden(); }

QString RowDetail::pretty(const QString& json) {
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || doc.isNull()) return {};
    return QString::fromUtf8(doc.toJson(QJsonDocument::Indented)).trimmed();
}

QString RowDetail::minified(const QString& json) {
    QJsonParseError error;
    const QJsonDocument doc = QJsonDocument::fromJson(json.toUtf8(), &error);
    if (error.error != QJsonParseError::NoError || doc.isNull()) return {};
    return QString::fromUtf8(doc.toJson(QJsonDocument::Compact));
}

void RowDetail::setFields(const QList<Field>& fields) {
    // The field being typed in keeps its text when the same field comes back.
    int focused = -1;
    QString typed;
    for (int i = 0; i < rows_.size(); ++i)
        if (rows_[i].editor->hasFocus() && rows_[i].editor->isChanged()) {
            focused = i;
            typed = rows_[i].editor->toPlainText();
        }
    const bool sameShape = fields.size() == fields_.size() &&
                           std::equal(fields.begin(), fields.end(), fields_.begin(),
                                      [](const Field& a, const Field& b) { return a.name == b.name; });
    if (!sameShape) {
        for (const Row& row : std::as_const(rows_)) row.widget->deleteLater();
        rows_.clear();
    }
    fields_ = fields;
    const bool prettyJson = GridOptions::instance().autoPrettyJson();
    for (int i = 0; i < fields_.size(); ++i) {
        const Field& f = fields_[i];
        if (!sameShape) {
            Row row;
            row.widget = new QWidget(list_);
            row.widget->setObjectName(QStringLiteral("FieldRow"));
            // A field is as tall as its label and box; spare room stays below the last one.
            row.widget->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
            auto* box = new QVBoxLayout(row.widget);
            box->setContentsMargins(0, 0, 0, 0);
            box->setSpacing(metric::s4 + metric::hairline * 2);  // the label clear of its box
            auto* header = new QHBoxLayout;
            header->setContentsMargins(0, 0, 0, 0);
            header->setSpacing(metric::s4);
            row.name = new QLabel(row.widget);
            row.name->setTextFormat(Qt::RichText);
            row.name->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
            header->addWidget(row.name, 1);
            row.editor = new FieldEditor(row.widget);
            row.editor->setMenu([this, i](QMenu* menu) { fillQuickValues(menu, i); }, header, row.widget);
            box->addLayout(header);
            box->addWidget(row.editor);
            listLayout_->insertWidget(listLayout_->count() - 2, row.widget);
            connect(row.editor, &FieldEditor::committed, this, [this, i] { commit(i); });
            rows_.append(row);
        }
        const Row& row = rows_[i];
        // As the inspector always showed them: the name in secondary, the type smaller and fainter.
        row.name->setText(QStringLiteral("<span style='color:%1'>%2</span>&nbsp;&nbsp;"
                                         "<span style='color:%3; font-size:%4pt'>%5</span>")
                              .arg(uikit::cssColor(Token::TextSecondary), f.name.toHtmlEscaped(),
                                   uikit::cssColor(Token::TextTertiary))
                              .arg(uikit::font(FontRole::Status).pointSizeF())
                              .arg(f.type.toHtmlEscaped()));
        QString shown = f.value;
        if (f.json && prettyJson && !f.mixed && !f.value.isNull())
            if (const QString nice = pretty(f.value); !nice.isEmpty()) shown = nice;
        // NULL, and a new row's cell that the server will leave NULL, show the grid's pill.
        const bool null = !f.mixed && (f.unset ? f.placeholder.isNull() : f.value.isNull());
        const QString placeholder = f.mixed ? tr("Multiple values") : f.unset ? f.placeholder : QString();
        row.editor->setChoice(f.boolean && f.editable);
        row.editor->setSingleLine(f.temporal);
        row.editor->setToolTip(f.temporal && !f.value.isNull() && !f.mixed ? f.value : QString());
        if (i == focused && sameShape) continue;  // keep what's being typed
        row.editor->setValue(f.mixed || f.unset ? QString() : shown, placeholder, null);
        row.editor->setReadOnly(!f.editable);
    }
    filter();
}

void RowDetail::commit(int field) {
    if (field < 0 || field >= rows_.size()) return;
    FieldEditor* editor = rows_[field].editor;
    if (!editor->isChanged() || !fields_[field].editable) return;
    const Field& f = fields_[field];
    QString text = editor->toPlainText();
    // Pretty JSON that still means the same thing isn't an edit.
    if (f.json && !f.value.isNull() && !minified(text).isEmpty() && minified(text) == minified(f.value)) {
        editor->setValue(text, editor->placeholderText());
        return;
    }
    // Cleared over NULL leaves NULL; anything typed is text.
    if (text.isEmpty() && (f.value.isNull() || f.mixed || f.unset)) {
        editor->setValue(text, editor->placeholderText());
        return;
    }
    editor->setValue(text, editor->placeholderText());
    emit edited(field, text);
}

void RowDetail::fillQuickValues(QMenu* menu, int field) {
    if (field < 0 || field >= fields_.size()) return;
    const Field f = fields_[field];
    const auto set = [this, field](const QString& value) { emit edited(field, value); };
    if (f.boolean) {
        const QString current = rows_[field].editor->toPlainText();
        for (const QString& word : {QStringLiteral("true"), QStringLiteral("false")}) {
            QAction* pick = menu->addAction(word, this, [set, word] { set(word); });
            pick->setCheckable(true);
            pick->setChecked(!f.mixed && current == word);
            pick->setEnabled(f.editable);
        }
        menu->addSeparator();
    }
    QAction* null = menu->addAction(QStringLiteral("NULL"), this, [set] { set(QString()); });
    null->setEnabled(f.editable && f.nullable);
    menu->addAction(QStringLiteral("DEFAULT"), this, [set] { set(rowan::sqlvalue::defaultValue()); })->setEnabled(f.editable);
    if (f.textual) menu->addAction(QStringLiteral("EMPTY"), this, [set] { set(QStringLiteral("")); })->setEnabled(f.editable);
    if (f.temporal) menu->addAction(QStringLiteral("now()"), this, [set] { set(rowan::sqlvalue::now()); })->setEnabled(f.editable);
    const QString current = rows_[field].editor->toPlainText();
    if (!f.bytea && (f.json || !pretty(current).isEmpty())) {
        menu->addSeparator();
        menu->addAction(tr("PRETTY"), this, [this, field, current, set, f] {
            const QString nice = pretty(current);
            if (nice.isEmpty()) return;
            if (f.editable && nice != f.value) set(nice);
            else rows_[field].editor->setValue(nice, rows_[field].editor->placeholderText());
        })->setEnabled(!pretty(current).isEmpty());
        menu->addAction(tr("MINIFY"), this, [this, field, current, set, f] {
            const QString small = minified(current);
            if (small.isEmpty()) return;
            if (f.editable && small != f.value) set(small);
            else rows_[field].editor->setValue(small, rows_[field].editor->placeholderText());
        })->setEnabled(!minified(current).isEmpty());
    }
    menu->addSeparator();
    menu->addAction(tr("Add a File…"), this, [this, set, f] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Add a File"));
        if (path.isEmpty()) return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxFileBytes) return;
        const QByteArray bytes = file.readAll();
        set(f.bytea ? QStringLiteral("\\x") + QString::fromLatin1(bytes.toHex()) : QString::fromUtf8(bytes));
    })->setEnabled(f.editable);
}

// Names that match, as Settings says: fuzzy, or plain contains.
void RowDetail::filter() {
    const QString text = search_->text().trimmed();
    const bool fuzzy = GridOptions::instance().fuzzyFieldSearch();
    int shown = 0;
    for (int i = 0; i < rows_.size(); ++i) {
        const QString& name = fields_.value(i).name;
        const bool match = text.isEmpty() || (fuzzy ? rowan::fuzzyMatch(text, name).has_value()
                                                    : name.contains(text, Qt::CaseInsensitive));
        rows_[i].widget->setVisible(match);
        shown += match ? 1 : 0;
    }
    none_->setVisible(shown == 0 && !rows_.isEmpty());
}
