#include "QuerySheets.h"
#include "Counted.h"

#include "uikit/IconButton.h"

#include <QComboBox>

#include <QCheckBox>
#include <QDateTime>
#include <QKeyEvent>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>

#include <utility>

#include "ConnectionTags.h"
#include "DateText.h"
#include "Durations.h"
#include "SqlEditor.h"
#include "uikit/SearchField.h"
#include "uikit/Theme.h"

using uikit::FontRole;
namespace metric = uikit::metric;

namespace {

constexpr int kHistoryLimit = 200;
constexpr int kHistorySearchMs = 200;
constexpr int kHistoryListHeight = 280;
constexpr int kHistoryLineChars = 90;
constexpr int kEditSqlHeight = 220;  // the edit sheet's SQL, a dozen lines

QVBoxLayout* sheetLayout(QWidget* content) {
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(metric::sheetMarginX, metric::sheetMarginY, metric::sheetMarginX, metric::sheetMarginY);
    layout->setSpacing(metric::sheetSpacing);
    return layout;
}

QLabel* titleLabel(QWidget* parent) {
    auto* label = new QLabel(parent);
    label->setFont(uikit::font(FontRole::Title));
    label->setWordWrap(true);  // a long name in it wraps rather than being cut off
    return label;
}

}  // namespace

void markDestructive(QPushButton* button) {
    button->setProperty("destructive", true);
    button->setProperty("primary", false);
    button->setAutoDefault(false);
    button->setDefault(false);
    const auto tint = [button] {
        QPalette palette = button->palette();
        palette.setColor(QPalette::ButtonText, uikit::color(uikit::Token::DangerText));
        button->setPalette(palette);
    };
    tint();
    QObject::connect(&uikit::Theme::instance(), &uikit::Theme::changed, button, tint);
}

SheetOptions::SheetOptions(QWidget* parent) : QWidget(parent) {
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(metric::s8);
    hide();
}

void SheetOptions::set(const QList<std::pair<QString, bool>>& options) {
    qDeleteAll(boxes_);
    boxes_.clear();
    for (const auto& [label, on] : options) {
        auto* box = new QCheckBox(label, this);
        box->setChecked(on);
        layout()->addWidget(box);
        boxes_.append(box);
    }
    setVisible(!boxes_.isEmpty());
}

bool SheetOptions::checked(int option) const {
    const QCheckBox* box = boxes_.value(option);
    return box && box->isChecked();
}

ConfirmSheet::ConfirmSheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    auto* content = new QWidget(this);
    auto* layout = sheetLayout(content);
    title_ = titleLabel(content);
    text_ = new QLabel(content);
    text_->setProperty("role", "secondary");
    text_->setWordWrap(true);
    typed_ = new QLineEdit(content);
    typed_->setObjectName(QStringLiteral("ConfirmTyped"));
    typed_->hide();
    error_ = new QLabel(content);
    error_->setObjectName(QStringLiteral("ConfirmError"));
    error_->setProperty("role", "danger");
    error_->setWordWrap(true);
    error_->hide();
    buttonRow_ = new QWidget(content);
    auto* row = new QHBoxLayout(buttonRow_);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(metric::s4);
    options_ = new SheetOptions(content);
    layout->addWidget(title_);
    layout->addWidget(text_);
    layout->addWidget(options_);
    layout->addWidget(typed_);
    layout->addWidget(error_);
    layout->addWidget(buttonRow_);
    setContent(content);
    connect(this, &SlidePanel::dismissed, this, [this] { finish(-1); });
    // Landed, the panel takes the focus: a field to type in gets it back.
    connect(this, &SlidePanel::opened, this, [this] {
        if (typed_->isVisibleTo(this)) typed_->setFocus(Qt::OtherFocusReason);
    });
    // Closed some other way, by whoever opened it or a window going away, a pending
    // question is answered as Esc would. Afterwards, so an answer that asks again
    // doesn't open into the closing slide.
    connect(this, &SlidePanel::openChanged, this, [this](bool open) {
        if (open || !done_) return;
        QTimer::singleShot(0, this, [done = std::exchange(done_, nullptr)] { done(-1); });
    });
}

// A question asked over one still open answers that one first, as Esc would, so
// whatever waits on it (a close, a quit) isn't left waiting.
void ConfirmSheet::replaceDone(std::function<void(int)> done) {
    while (auto old = std::exchange(done_, nullptr)) old(-1);
    done_ = std::move(done);
}

QString ConfirmSheet::titleText() const { return title_->text(); }

void ConfirmSheet::ask(const QString& title, const QString& text, const QStringList& buttons,
                       std::function<void(int)> done, int destructive) {
    replaceDone(std::move(done));
    expected_.clear();
    check_ = nullptr;
    typed_->hide();
    build(title, text, buttons, destructive);
    slideOpen();
}

void ConfirmSheet::askSecret(const QString& title, const QString& text, std::function<bool(const QString&)> check,
                             const QString& wrong, const QStringList& buttons, std::function<void(int)> done) {
    replaceDone(std::move(done));
    expected_.clear();
    check_ = std::move(check);
    build(title, text, buttons);
    error_->setText(wrong);
    typed_->clear();
    typed_->setEchoMode(QLineEdit::Password);
    typed_->setPlaceholderText(tr("Database password"));
    typed_->setAccessibleName(tr("Database password"));
    typed_->show();
    if (primary_) primary_->setEnabled(false);
    connect(typed_, &QLineEdit::textChanged, this, [this](const QString& text) {
        error_->hide();
        if (primary_) primary_->setEnabled(!text.isEmpty());
    });
    slideOpen();
    typed_->setFocus();
}

void ConfirmSheet::askSafeMode(const QString& title, const QString& lead, const QString& name, rowan::SafeMode mode,
                               const QString& password, const QString& purpose, const QStringList& buttons,
                               std::function<void(int)> done) {
    const QString level = connectiontags::safeModeTitle(mode);
    const QString before = lead.isEmpty() ? QString() : lead + QStringLiteral("\n\n");
    if (password.isEmpty()) {
        // No password to know, so typing the name is the deliberate step instead.
        askTyped(title, before + tr("%1 is in %2 and signs in without a password. Type its name to %3.").arg(name, level, purpose),
                 name, buttons, std::move(done));
        return;
    }
    askSecret(title, before + tr("%1 is in %2. Enter its database password to %3.").arg(name, level, purpose),
              [password](const QString& typed) { return typed == password; },
              tr("That isn't the database password for %1.").arg(name), buttons, std::move(done));
}

void ConfirmSheet::askTyped(const QString& title, const QString& text, const QString& typed, const QStringList& buttons,
                            std::function<void(int)> done, int destructive) {
    replaceDone(std::move(done));
    expected_ = typed;
    check_ = nullptr;
    build(title, text, buttons, destructive);
    typed_->setEchoMode(QLineEdit::Normal);
    typed_->clear();
    typed_->setPlaceholderText(typed);
    typed_->setAccessibleName(tr("Type %1 to continue").arg(typed));
    typed_->show();
    if (primary_) primary_->setEnabled(false);
    slideOpen();
    typed_->setFocus();
}

void ConfirmSheet::build(const QString& title, const QString& text, const QStringList& buttons, int destructive) {
    title_->setText(title);
    text_->setText(text);
    text_->setVisible(!text.isEmpty());  // no gap where there's nothing to say
    error_->hide();
    options_->set(std::exchange(pendingOptions_, {}));

    auto* row = static_cast<QHBoxLayout*>(buttonRow_->layout());
    // Later, not now: a question asked from an answer's handler is built while the
    // button that was clicked is still mid-signal.
    while (QLayoutItem* item = row->takeAt(0)) {
        if (QWidget* old = item->widget()) {
            old->hide();
            old->setParent(nullptr);  // out of the sheet's children now, gone at the next turn
            old->deleteLater();
        }
        delete item;
    }
    row->addStretch();
    primary_ = nullptr;
    default_ = nullptr;
    buttons_.clear();
    // Enter's button, drawn as the primary one: the last, or with a destructive
    // button, the last that isn't.
    int preferred = int(buttons.size()) - 1;
    while (preferred >= 0 && preferred == destructive) --preferred;
    for (int i = 0; i < buttons.size(); ++i) {
        auto* button = new QPushButton(buttons[i], buttonRow_);
        button->setAutoDefault(false);
        if (i == buttons.size() - 1) primary_ = button;
        if (i == destructive) {
            markDestructive(button);
        } else if (i == preferred) {
            button->setProperty("primary", true);
            default_ = button;
        }
        buttons_.append(button);
        connect(button, &QPushButton::clicked, this, [this, i, last = i == buttons.size() - 1] {
            // A wrong password: say so and stay, as a login does.
            if (last && check_ && !check_(typed_->text())) {
                error_->show();
                typed_->selectAll();
                typed_->setFocus();
                return;
            }
            finish(i);
        });
        row->addWidget(button);
    }
    typed_->disconnect(this);
    connect(typed_, &QLineEdit::textChanged, this, [this](const QString& text) {
        if (primary_ && !expected_.isEmpty()) primary_->setEnabled(text == expected_);
    });
    connect(typed_, &QLineEdit::returnPressed, this, [this] {
        if (primary_ && primary_->isEnabled()) primary_->click();
    });
}

// Enter presses the focused button when the keyboard put focus on one, as on
// Windows; otherwise the default, which is never the destructive one.
void ConfirmSheet::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        auto* focused = qobject_cast<QPushButton*>(focusWidget());
        if (focused && buttons_.contains(focused)) {
            focused->click();
        } else if (focusWidget() != typed_ && default_ && default_->isEnabled()) {
            default_->click();
        }
        return;
    }
    SlidePanel::keyPressEvent(event);
}

void ConfirmSheet::finish(int choice) {
    check_ = nullptr;
    if (typed_) typed_->clear();  // a password typed here doesn't stay in the field
    auto done = std::exchange(done_, nullptr);
    slideClosed();
    if (done) done(choice);
}

PromptSheet::PromptSheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    setObjectName(QStringLiteral("PromptSheet"));
    auto* content = new QWidget(this);
    auto* layout = sheetLayout(content);
    title_ = titleLabel(content);
    text_ = new QLabel(content);
    text_->setProperty("role", "secondary");
    text_->setWordWrap(true);
    field_ = new QLineEdit(content);
    field_->setObjectName(QStringLiteral("PromptField"));
    field_->setMinimumWidth(0);  // the sheet sets the width; the field fills it inside the margins
    auto* cancel = new QPushButton(tr("Cancel"), content);
    accept_ = new QPushButton(content);
    accept_->setProperty("primary", true);
    accept_->setDefault(true);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(accept_);
    options_ = new SheetOptions(content);
    layout->addWidget(title_);
    layout->addWidget(text_);
    layout->addWidget(field_);
    layout->addWidget(options_);
    layout->addLayout(buttons);
    setContent(content);
    connect(cancel, &QPushButton::clicked, this, [this] { finish(false); });
    connect(accept_, &QPushButton::clicked, this, [this] { finish(true); });
    connect(field_, &QLineEdit::returnPressed, this, [this] { finish(true); });
    connect(field_, &QLineEdit::textChanged, this, [this](const QString& text) {
        accept_->setEnabled(allowEmpty_ || !text.trimmed().isEmpty());
    });
    connect(this, &SlidePanel::dismissed, this, [this] { finish(false); });
    connect(this, &SlidePanel::opened, field_, qOverload<>(&QWidget::setFocus));
}

void PromptSheet::ask(const QString& title, const QString& text, const QString& placeholder, const QString& value,
                      bool secret, const QString& accept, std::function<void(bool, const QString&)> done, bool allowEmpty) {
    done_ = std::move(done);
    allowEmpty_ = allowEmpty;
    title_->setText(title);
    text_->setText(text);
    text_->setVisible(!text.isEmpty());
    field_->setEchoMode(secret ? QLineEdit::Password : QLineEdit::Normal);
    field_->setPlaceholderText(placeholder);
    field_->setText(value);
    field_->selectAll();
    accept_->setText(accept);
    accept_->setEnabled(allowEmpty || !value.trimmed().isEmpty());
    options_->set(std::exchange(pendingOptions_, {}));
    slideOpen();
}

void PromptSheet::finish(bool accepted) {
    if (accepted && !accept_->isEnabled()) return;
    const QString text = field_->text();
    slideClosed();
    if (auto done = std::exchange(done_, nullptr)) done(accepted, accepted ? text : QString());
}

VariablesSheet::VariablesSheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    setObjectName(QStringLiteral("VariablesSheet"));
    content_ = new QWidget(this);
    auto* layout = sheetLayout(content_);
    auto* title = titleLabel(content_);
    title->setText(tr("Variables"));
    auto* text = new QLabel(tr("Each value is sent apart from the SQL, so it can't change the statement. "
                               "Quotes are optional, and NULL is a null."),
                            content_);
    text->setProperty("role", "secondary");
    text->setWordWrap(true);
    rows_ = new QVBoxLayout;
    rows_->setContentsMargins(0, 0, 0, 0);

    cleanup_ = new QPushButton(content_);
    cleanup_->setObjectName(QStringLiteral("VariablesCleanup"));
    cleanup_->setToolTip(tr("Forget the saved values of variables this query doesn't use"));
    auto* cancel = new QPushButton(tr("Cancel"), content_);
    apply_ = new QPushButton(tr("Apply"), content_);
    apply_->setProperty("primary", true);
    apply_->setDefault(true);
    apply_->setToolTip(tr("Run with these values (Ctrl+Enter)"));
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(cleanup_);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(apply_);

    layout->addWidget(title);
    layout->addWidget(text);
    layout->addLayout(rows_);
    layout->addLayout(buttons);
    setContent(content_);

    connect(apply_, &QPushButton::clicked, this, &VariablesSheet::apply);
    connect(cancel, &QPushButton::clicked, this, [this] {
        done_ = nullptr;
        slideClosed();
    });
    connect(this, &SlidePanel::dismissed, this, [this] {
        done_ = nullptr;
        slideClosed();
    });
    connect(cleanup_, &QPushButton::clicked, this, [this] {
        QStringList unused = EditorOptions::instance().paramValues(connection_).keys();
        for (const QString& name : std::as_const(names_)) unused.removeAll(name);
        EditorOptions::instance().forgetParamValues(connection_, unused);
        updateCleanup();
    });
    connect(this, &SlidePanel::opened, this, [this] {
        if (fields_.isEmpty()) return;
        fields_.first()->setFocus();
        fields_.first()->selectAll();
    });
}

void VariablesSheet::present(const QString& connection, const QStringList& names,
                             std::function<void(const QHash<QString, QString>&)> done) {
    connection_ = connection;
    names_ = names;
    done_ = std::move(done);
    delete group_;
    fields_.clear();
    auto* group = new uikit::FormGroup(content_);
    group_ = group;
    const QHash<QString, QString> saved = EditorOptions::instance().paramValues(connection);
    for (const QString& name : names) {
        auto* field = new QLineEdit(group);
        field->setObjectName(QStringLiteral("Variable_") + name);
        field->setFont(uikit::font(FontRole::Data));
        field->setPlaceholderText(tr("Value"));
        field->setText(saved.value(name));
        field->installEventFilter(this);
        // A ? goes by its place: the first ?, the second.
        group->addRow(name.startsWith(u'?') ? tr("? %1").arg(name.mid(1)) : name, field);
        fields_.append(field);
    }
    rows_->addWidget(group);
    updateCleanup();
    slideOpen();
}

void VariablesSheet::updateCleanup() {
    QStringList unused = EditorOptions::instance().paramValues(connection_).keys();
    for (const QString& name : std::as_const(names_)) unused.removeAll(name);
    cleanup_->setText(tr("Cleanup (%1)").arg(unused.size()));
    cleanup_->setVisible(!unused.isEmpty());
}

void VariablesSheet::apply() {
    QHash<QString, QString> values;
    for (int i = 0; i < fields_.size(); ++i) values.insert(names_[i], fields_[i]->text());
    EditorOptions::instance().rememberParamValues(connection_, values);
    auto done = std::exchange(done_, nullptr);
    slideClosed();
    if (done) done(values);
}

// Enter goes to the next value, and applies from the last; Ctrl+Enter applies from any.
bool VariablesSheet::eventFilter(QObject* watched, QEvent* event) {
    auto* field = qobject_cast<QLineEdit*>(watched);
    if (field && fields_.contains(field) && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            event->accept();
            if (event->type() == QEvent::ShortcutOverride) return true;
            const int at = int(fields_.indexOf(field));
            if ((key->modifiers() & Qt::ControlModifier) || at == fields_.size() - 1) {
                apply();
            } else {
                fields_[at + 1]->setFocus();
                fields_[at + 1]->selectAll();
            }
            return true;
        }
    }
    return SlidePanel::eventFilter(watched, event);
}

SaveQuerySheet::SaveQuerySheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    auto* content = new QWidget(this);
    auto* layout = sheetLayout(content);
    auto* title = titleLabel(content);
    title->setText(tr("Add to Queries"));
    name_ = new QLineEdit(content);
    folder_ = new QLineEdit(content);
    folder_->setPlaceholderText(tr("Optional"));
    keywords_ = new QLineEdit(content);
    keywords_->setObjectName(QStringLiteral("SaveQueryKeywords"));
    keywords_->setPlaceholderText(tr("Optional; typing one in an editor offers this query"));
    global_ = new QCheckBox(tr("Available on all connections"), content);

    auto* group = new uikit::FormGroup(content);
    group->addRow(tr("Name"), name_);
    group->addRow(tr("Folder"), folder_);
    group->addRow(tr("Keywords"), keywords_);
    group->addRow(QString(), global_);

    auto* cancel = new QPushButton(tr("Cancel"), content);
    auto* save = new QPushButton(tr("Save"), content);
    save->setProperty("primary", true);
    save->setDefault(true);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(save);

    layout->addWidget(title);
    layout->addWidget(group);
    layout->addLayout(buttons);
    setContent(content);

    const auto accept = [this] {
        const QString name = name_->text().trimmed();
        if (name.isEmpty()) return;
        slideClosed();
        emit accepted(name, folder_->text().trimmed(), splitKeywords(keywords_->text()), global_->isChecked());
    };
    connect(save, &QPushButton::clicked, this, accept);
    // Enter in any field saves, as the default button promises.
    for (QLineEdit* field : {name_, folder_, keywords_}) connect(field, &QLineEdit::returnPressed, this, accept);
    connect(cancel, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::opened, name_, [this] {
        name_->setFocus();
        name_->selectAll();
    });
}

void SaveQuerySheet::present(const QString& name) {
    name_->setText(name);
    folder_->clear();
    keywords_->clear();
    global_->setChecked(false);
    slideOpen();
}

QStringList splitKeywords(const QString& text) {
    QStringList out;
    for (const QString& word : QString(text).replace(u',', u' ').split(u' ', Qt::SkipEmptyParts))
        if (!out.contains(word, Qt::CaseInsensitive)) out.append(word);
    return out;
}

QueryEditSheet::QueryEditSheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    setObjectName(QStringLiteral("QueryEditSheet"));
    auto* content = new QWidget(this);
    auto* layout = sheetLayout(content);
    title_ = titleLabel(content);
    name_ = new QLineEdit(content);
    name_->setObjectName(QStringLiteral("QueryEditName"));
    folder_ = new QComboBox(content);
    folder_->setObjectName(QStringLiteral("QueryEditFolder"));
    folder_->setEditable(true);
    folder_->lineEdit()->setPlaceholderText(tr("None"));
    keywords_ = new QLineEdit(content);
    keywords_->setObjectName(QStringLiteral("QueryEditKeywords"));
    keywords_->setPlaceholderText(tr("Typing one in an editor offers this query"));
    editor_ = new SqlEditor(content);
    editor_->setObjectName(QStringLiteral("QueryEditSql"));
    editor_->setMinimumHeight(kEditSqlHeight);

    auto* group = new uikit::FormGroup(content);
    group->addRow(tr("Name"), name_);
    group->addRow(tr("Folder"), folder_);
    group->addRow(tr("Keywords"), keywords_);

    auto* cancel = new QPushButton(tr("Cancel"), content);
    save_ = new QPushButton(tr("Save"), content);
    save_->setProperty("primary", true);
    save_->setToolTip(tr("Save (Ctrl+S)"));
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(save_);

    layout->addWidget(title_);
    layout->addWidget(group);
    layout->addWidget(editor_, 1);
    layout->addLayout(buttons);
    setContent(content);

    for (QWidget* w : {static_cast<QWidget*>(name_), static_cast<QWidget*>(folder_->lineEdit()),
                       static_cast<QWidget*>(keywords_), static_cast<QWidget*>(editor_)})
        w->installEventFilter(this);
    connect(save_, &QPushButton::clicked, this, &QueryEditSheet::save);
    connect(name_, &QLineEdit::returnPressed, this, &QueryEditSheet::save);
    connect(keywords_, &QLineEdit::returnPressed, this, &QueryEditSheet::save);
    connect(folder_->lineEdit(), &QLineEdit::returnPressed, this, &QueryEditSheet::save);
    connect(name_, &QLineEdit::textChanged, this, [this](const QString& text) { save_->setEnabled(!text.trimmed().isEmpty()); });
    connect(cancel, &QPushButton::clicked, this, [this] {
        done_ = nullptr;
        slideClosed();
    });
    connect(this, &SlidePanel::dismissed, this, [this] {
        done_ = nullptr;
        slideClosed();
    });
    connect(this, &SlidePanel::opened, this, [this] {
        name_->setFocus();
        name_->selectAll();
    });
}

void QueryEditSheet::present(const QString& title, const QString& name, const QString& folder, const QStringList& folders,
                             const QStringList& keywords, const QString& sql, Done done) {
    done_ = std::move(done);
    title_->setText(title);
    name_->setText(name);
    folder_->clear();
    folder_->addItem(QString());
    folder_->addItems(folders);
    folder_->setCurrentText(folder);
    keywords_->setText(keywords.join(QStringLiteral(", ")));
    editor_->setPlainText(sql);
    save_->setEnabled(!name.trimmed().isEmpty());
    slideOpen();
}

void QueryEditSheet::save() {
    const QString name = name_->text().trimmed();
    if (name.isEmpty()) return;
    auto done = std::exchange(done_, nullptr);
    slideClosed();
    if (done) done(name, folder_->currentText().trimmed(), splitKeywords(keywords_->text()), editor_->toPlainText());
}

// Ctrl+S saves the query: the window's own Ctrl+S would commit table edits.
bool QueryEditSheet::eventFilter(QObject* watched, QEvent* event) {
    // Only the sheet's own fields: the panel also watches the window, whose Ctrl+S commits.
    const bool mine = watched == name_ || watched == folder_->lineEdit() || watched == keywords_ || watched == editor_;
    if (mine && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_S && key->modifiers() == Qt::ControlModifier) {
            event->accept();
            if (event->type() == QEvent::KeyPress) save();
            return true;
        }
    }
    return SlidePanel::eventFilter(watched, event);
}

HistorySheet::HistorySheet(rowan::LocalStore* store, uikit::FramelessWindow* host)
    : SlidePanel(Mode::Sheet, host),
      store_(store),
      field_(new uikit::SearchField),
      list_(new QListWidget),
      debounce_(new QTimer(this)) {
    auto* content = new QWidget(this);
    auto* layout = sheetLayout(content);
    auto* title = titleLabel(content);
    title->setText(tr("History"));

    field_->setParent(content);
    field_->setPlaceholderText(tr("Search everything you've run"));
    field_->setMinimumWidth(0);
    field_->setMaximumWidth(QWIDGETSIZE_MAX);
    list_->setParent(content);
    list_->setObjectName(QStringLiteral("HistoryList"));
    list_->setFixedHeight(kHistoryListHeight);
    list_->setFrameShape(QFrame::NoFrame);
    list_->setFont(uikit::font(FontRole::Ui));
    list_->setMouseTracking(true);  // hover needs moves without a button down
    list_->setWordWrap(false);
    list_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

    auto* close = new QPushButton(tr("Close"), content);
    auto* row = new QHBoxLayout;
    row->addStretch();
    row->addWidget(close);

    layout->addWidget(title);
    layout->addWidget(field_);
    layout->addWidget(list_);
    layout->addLayout(row);
    setContent(content);

    setDismissOnClickOutside(true);
    debounce_->setSingleShot(true);
    debounce_->setInterval(kHistorySearchMs);
    connect(debounce_, &QTimer::timeout, this, &HistorySheet::search);
    connect(field_, &QLineEdit::textChanged, debounce_, qOverload<>(&QTimer::start));
    connect(close, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::dismissed, this, &SlidePanel::slideClosed);
    connect(this, &SlidePanel::opened, field_, qOverload<>(&QWidget::setFocus));
    connect(list_, &QListWidget::itemActivated, this, [this](QListWidgetItem* item) {
        slideClosed();
        emit chosen(item->data(Qt::UserRole).toString());
    });
    connect(list_, &QListWidget::itemClicked, list_, &QListWidget::itemActivated);
}

void HistorySheet::present(const QString& connection) {
    connection_ = connection;
    field_->clear();
    search();
    slideOpen();
}

void HistorySheet::search() {
    store_->searchHistory(connection_, field_->text(), kHistoryLimit, this,
                          [this](const QList<rowan::HistoryEntry>& entries) {
        list_->clear();
        if (entries.isEmpty()) {
            auto* empty = new QListWidgetItem(tr("Nothing found"), list_);
            empty->setFlags(Qt::NoItemFlags);
        }
        for (const rowan::HistoryEntry& e : entries) {
            QString line = e.sql.simplified();
            if (line.size() > kHistoryLineChars)
                line = line.left(kHistoryLineChars) + QStringLiteral("…");
            QStringList meta = {datetext::shortDateTime(QDateTime::fromMSecsSinceEpoch(e.ranAt)),
                                durationText(e.elapsedMs)};
            if (!e.error.isEmpty()) meta.append(tr("failed"));
            else if (e.rows >= 0) meta.append(counted(e.rows, tr("1 row"), tr("%1 rows")));
            auto* item = new QListWidgetItem(line + QLatin1Char('\n') + meta.join(QStringLiteral(" · ")), list_);
            item->setData(Qt::UserRole, e.sql);
            item->setToolTip(e.sql);
        }
    });
}

SortSheet::SortSheet(uikit::FramelessWindow* host) : SlidePanel(Mode::Sheet, host) {
    setObjectName(QStringLiteral("SortSheet"));
    auto* content = new QWidget(this);
    auto* layout = sheetLayout(content);
    auto* title = titleLabel(content);
    title->setText(tr("Sort Multiple Columns"));
    auto* hint = new QLabel(tr("The first column sorts; the next ones break its ties, in order."), content);
    hint->setProperty("role", "secondary");
    hint->setWordWrap(true);
    rowsLayout_ = new QVBoxLayout;
    rowsLayout_->setSpacing(metric::s8);
    auto* add = new QPushButton(tr("Add Column"), content);
    add->setObjectName(QStringLiteral("SortAdd"));
    auto* clear = new QPushButton(tr("Clear"), content);
    clear->setObjectName(QStringLiteral("SortClear"));
    auto* cancel = new QPushButton(tr("Cancel"), content);
    apply_ = new QPushButton(tr("Sort"), content);
    apply_->setObjectName(QStringLiteral("SortApply"));
    apply_->setProperty("primary", true);
    apply_->setDefault(true);
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(add);
    buttons->addWidget(clear);
    buttons->addStretch();
    buttons->addWidget(cancel);
    buttons->addWidget(apply_);
    layout->addWidget(title);
    layout->addWidget(hint);
    layout->addLayout(rowsLayout_);
    layout->addLayout(buttons);
    setContent(content);
    connect(add, &QPushButton::clicked, this, [this] { addRow(); });
    connect(clear, &QPushButton::clicked, this, [this] {
        while (!rows_.isEmpty()) removeRow(0);
        addRow();
    });
    connect(cancel, &QPushButton::clicked, this, &SlidePanel::slideClosed);
    connect(apply_, &QPushButton::clicked, this, [this] {
        const QList<rowan::SortKey> chosen = sorts();
        slideClosed();
        if (done_) done_(chosen);
    });
}

void SortSheet::present(const QStringList& columns, const QList<rowan::SortKey>& sorts,
                        std::function<void(const QList<rowan::SortKey>&)> apply) {
    columns_ = columns;
    done_ = std::move(apply);
    while (!rows_.isEmpty()) removeRow(0);
    for (const rowan::SortKey& key : sorts) addRow(key);
    if (rows_.isEmpty()) addRow();
    slideOpen();
}

void SortSheet::addRow(const rowan::SortKey& key) {
    Row row;
    row.widget = new QWidget(this);
    row.widget->setObjectName(QStringLiteral("SortRow"));
    auto* layout = new QHBoxLayout(row.widget);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(metric::s8);
    row.column = new QComboBox(row.widget);
    row.column->setObjectName(QStringLiteral("SortColumn"));
    row.column->setAccessibleName(tr("Column"));
    row.column->addItem(tr("None"), QString());
    for (const QString& name : std::as_const(columns_)) row.column->addItem(name, name);
    row.column->setCurrentIndex(qMax(0, row.column->findData(key.column)));
    row.direction = new QComboBox(row.widget);
    row.direction->setObjectName(QStringLiteral("SortDirection"));
    row.direction->setAccessibleName(tr("Direction"));
    row.direction->addItems({tr("Ascending"), tr("Descending")});
    row.direction->setCurrentIndex(key.ascending ? 0 : 1);
    auto* remove = new uikit::IconButton(QStringLiteral("minus"), tr("Remove Column"), row.widget);
    layout->addWidget(row.column, 1);
    layout->addWidget(row.direction);
    layout->addWidget(remove);
    QWidget* w = row.widget;
    connect(remove, &uikit::IconButton::clicked, this, [this, w] {
        for (int i = 0; i < rows_.size(); ++i)
            if (rows_[i].widget == w) removeRow(i);
        if (rows_.isEmpty()) addRow();
    });
    rows_.append(row);
    rowsLayout_->addWidget(row.widget);
}

void SortSheet::removeRow(int at) {
    if (at < 0 || at >= rows_.size()) return;
    rows_[at].widget->deleteLater();
    rows_.removeAt(at);
}

QList<rowan::SortKey> SortSheet::sorts() const {
    QList<rowan::SortKey> out;
    for (const Row& row : rows_) {
        const QString column = row.column->currentData().toString();
        bool seen = false;
        for (const rowan::SortKey& key : out) seen = seen || key.column == column;
        if (!column.isEmpty() && !seen) out.append({column, row.direction->currentIndex() == 0});
    }
    return out;
}
