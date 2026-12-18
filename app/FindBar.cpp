#include "FindBar.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QVBoxLayout>

#include "SqlEditor.h"
#include "uikit/IconButton.h"
#include "uikit/SearchField.h"
#include "uikit/Theme.h"

#include <QLocale>
#include <QTimer>

namespace metric = uikit::metric;

namespace {
// Matches kept and tinted at most, as VS Code caps them; past it the count reads
// "1,000+" and F3 searches on from the caret.
constexpr int kMaxMatches = 1000;
constexpr int kResearchDelayMs = 250;  // a large script searches again once typing pauses
constexpr int kTypingDelayMs = 150;    // and searches the field's text once its typing pauses
}  // namespace

FindBar::FindBar(SqlEditor* editor, QWidget* parent) : QWidget(parent), editor_(editor) {
    setObjectName(QStringLiteral("FindBar"));
    find_ = new uikit::SearchField(this);
    find_->setObjectName(QStringLiteral("FindField"));
    find_->setPlaceholderText(tr("Find"));
    find_->setAccessibleName(tr("Find"));
    find_->setMaximumWidth(QWIDGETSIZE_MAX);
    count_ = new QLabel(this);
    count_->setObjectName(QStringLiteral("FindCount"));
    count_->setProperty("role", "secondary");
    case_ = new uikit::IconButton(QStringLiteral("case-sensitive"), tr("Match Case"), this);
    word_ = new uikit::IconButton(QStringLiteral("whole-word"), tr("Whole Word"), this);
    regex_ = new uikit::IconButton(QStringLiteral("regex"), tr("Regular Expression"), this);
    previous_ = new uikit::IconButton(QStringLiteral("chevron-up"), tr("Previous Match (Shift+F3)"), this);
    next_ = new uikit::IconButton(QStringLiteral("chevron-down"), tr("Next Match (F3)"), this);
    close_ = new uikit::IconButton(QStringLiteral("x"), tr("Close (Esc)"), this);
    for (uikit::IconButton* toggle : {case_, word_, regex_}) {
        toggle->setCheckable(true);
        toggle->setProperty("noShortcut", true);  // no default key
    }

    replace_ = new QLineEdit(this);
    replace_->setObjectName(QStringLiteral("ReplaceField"));
    replace_->setPlaceholderText(tr("Replace"));
    replace_->setAccessibleName(tr("Replace with"));
    replaceOne_ = new QPushButton(tr("Replace"), this);
    replaceAll_ = new QPushButton(tr("Replace All"), this);

    auto* findRow = new QHBoxLayout;
    findRow->setSpacing(metric::s4);
    findRow->addWidget(find_, 1);
    findRow->addWidget(count_);
    findRow->addWidget(case_);
    findRow->addWidget(word_);
    findRow->addWidget(regex_);
    findRow->addWidget(previous_);
    findRow->addWidget(next_);
    findRow->addWidget(close_);
    replaceRow_ = new QWidget(this);
    auto* replaceRow = new QHBoxLayout(replaceRow_);
    replaceRow->setContentsMargins(0, 0, 0, 0);
    replaceRow->setSpacing(metric::s4);
    replaceRow->addWidget(replace_, 1);
    replaceRow->addWidget(replaceOne_);
    replaceRow->addWidget(replaceAll_);
    replaceRow_->hide();

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::s8, metric::s4, metric::s8, metric::s4);
    layout->setSpacing(metric::s4);
    layout->addLayout(findRow);
    layout->addWidget(replaceRow_);
    hide();

    // In a large script every key would scan it all; the search waits for a pause.
    typingTimer_ = new QTimer(this);
    typingTimer_->setSingleShot(true);
    typingTimer_->setInterval(kTypingDelayMs);
    connect(typingTimer_, &QTimer::timeout, this, [this] {
        if (isVisible()) search(true);
    });
    connect(find_, &QLineEdit::textChanged, this, [this] {
        if (editor_->isLarge()) typingTimer_->start();
        else search(true);
    });
    connect(case_, &QAbstractButton::toggled, this, [this] { search(true); });
    connect(word_, &QAbstractButton::toggled, this, [this] { search(true); });
    connect(regex_, &QAbstractButton::toggled, this, [this] { search(true); });
    connect(previous_, &QAbstractButton::clicked, this, &FindBar::findPrevious);
    connect(next_, &QAbstractButton::clicked, this, &FindBar::findNext);
    connect(close_, &QAbstractButton::clicked, this, &FindBar::close);
    connect(replaceOne_, &QPushButton::clicked, this, &FindBar::replaceOne);
    connect(replaceAll_, &QPushButton::clicked, this, &FindBar::replaceAll);
    // The text changes under it: the matches follow, in a large script once typing pauses.
    researchTimer_ = new QTimer(this);
    researchTimer_->setSingleShot(true);
    researchTimer_->setInterval(kResearchDelayMs);
    connect(researchTimer_, &QTimer::timeout, this, [this] {
        if (isVisible()) search(false);
    });
    connect(editor_, &QPlainTextEdit::textChanged, this, [this] {
        if (!isVisible() || replacing_) return;
        if (editor_->isLarge()) researchTimer_->start();
        else search(false);
    });
    find_->installEventFilter(this);
    replace_->installEventFilter(this);
}

bool FindBar::isReplacing() const { return !replaceRow_->isHidden(); }

void FindBar::openFind(const QString& text) { open(false, text); }
void FindBar::openReplace(const QString& text) { open(true, text); }

void FindBar::open(bool replace, const QString& text) {
    QString seed = text;
    if (seed.isEmpty()) {
        const QString selected = editor_->textCursor().selectedText();
        if (!selected.contains(QChar::ParagraphSeparator)) seed = selected;
    }
    replaceRow_->setVisible(replace);
    show();
    if (!seed.isEmpty() && seed != find_->text()) find_->setText(seed);  // searches
    else search(true);
    find_->setFocus();
    find_->selectAll();
}

void FindBar::close() {
    typingTimer_->stop();
    hide();
    matches_.clear();
    current_ = -1;
    editor_->setSearchMatches({});
    editor_->setFocus();
}

QTextDocument::FindFlags FindBar::flags() const {
    QTextDocument::FindFlags out;
    if (case_->isChecked()) out |= QTextDocument::FindCaseSensitively;
    if (word_->isChecked()) out |= QTextDocument::FindWholeWords;
    return out;
}

// Every match, tinted. Typing picks the first at or after the caret, as editors do.
// The field as a regular expression: Match Case and Whole Word apply to it too.
QRegularExpression FindBar::pattern() const {
    QString text = find_->text();
    if (word_->isChecked()) text = QStringLiteral("\\b(?:%1)\\b").arg(text);
    // ^ and $ at each line, . never a line break: \n is how a pattern crosses lines.
    QRegularExpression::PatternOptions options =
        QRegularExpression::UseUnicodePropertiesOption | QRegularExpression::MultilineOption;
    if (!case_->isChecked()) options |= QRegularExpression::CaseInsensitiveOption;
    return QRegularExpression(text, options);
}

// Where the matches are, the first limit of them (all with limit < 0), and with a
// pattern what each one's replacement is.
QList<std::pair<int, int>> FindBar::spans(int limit, QStringList* replacements) const {
    QList<std::pair<int, int>> out;
    const QString needle = find_->text();
    if (needle.isEmpty()) return out;
    if (regex_->isChecked()) {
        const QRegularExpression re = pattern();
        if (!re.isValid()) return out;
        // A match of nothing (^, a*) moves on a character, so the search can't stall.
        // Over the whole text, so a match can cross lines; the editor's lines are
        // joined by \n, one character each, so positions carry over as they are.
        const QString text = editor_->toPlainText();
        QRegularExpressionMatchIterator it = re.globalMatch(text);
        while (it.hasNext() && (limit < 0 || out.size() < limit)) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0) continue;  // ^ alone, a*: nothing to show or replace
            out.append({int(m.capturedStart()), int(m.capturedEnd())});
            if (replacements) replacements->append(expand(replace_->text(), m));
        }
        return out;
    }
    // In the text itself, with the same rules as QTextDocument::find: a find there per
    // match took 3.7 s for 65,000 of them in a 5 MB script.
    const QString text = editor_->toPlainText();
    const Qt::CaseSensitivity cs = flags().testFlag(QTextDocument::FindCaseSensitively) ? Qt::CaseSensitive : Qt::CaseInsensitive;
    const bool whole = flags().testFlag(QTextDocument::FindWholeWords);
    for (qsizetype at = text.indexOf(needle, 0, cs); at >= 0 && (limit < 0 || out.size() < limit);) {
        const qsizetype end = at + needle.size();
        if (whole && ((at > 0 && text[at - 1].isLetterOrNumber()) || (end < text.size() && text[end].isLetterOrNumber()))) {
            at = text.indexOf(needle, at + 1, cs);
            continue;
        }
        out.append({int(at), int(end)});
        at = text.indexOf(needle, end, cs);
    }
    return out;
}

void FindBar::searchTyped() {
    if (!typingTimer_->isActive()) return;
    current_ = -1;  // a new text: none of its matches is picked yet
    search(false);  // F3 and Enter do their own moving
}

void FindBar::search(bool moveToNearest) {
    researchTimer_->stop();
    typingTimer_->stop();
    matches_.clear();
    patternError_.clear();
    capped_ = false;
    if (!find_->text().isEmpty() && regex_->isChecked() && !pattern().isValid()) patternError_ = pattern().errorString();
    QList<std::pair<int, int>> found = spans(kMaxMatches + 1);
    if (found.size() > kMaxMatches) {
        capped_ = true;
        found.resize(kMaxMatches);
    }
    for (const auto& [start, end] : std::as_const(found)) {
        QTextCursor at(editor_->document());
        at.setPosition(start);
        at.setPosition(end, QTextCursor::KeepAnchor);
        matches_.append(at);
    }
    editor_->setSearchMatches(matches_, -1);
    if (matches_.isEmpty()) {
        current_ = -1;
    } else if (moveToNearest) {
        const int from = editor_->textCursor().selectionStart();
        // Typed with the caret past the matches kept: the nearest is found from there.
        if (capped_ && from > matches_.last().selectionStart() && selectFound(from, false)) {
            updateCount();
            return;
        }
        int pick = 0;
        for (int i = 0; i < matches_.size(); ++i)
            if (matches_[i].selectionStart() >= from) {
                pick = i;
                break;
            }
        select(pick);
    } else {
        current_ = qMin(current_, int(matches_.size()) - 1);
        editor_->setSearchMatches(matches_, current_);
    }
    updateCount();
}

void FindBar::select(int index) {
    if (matches_.isEmpty()) return;
    current_ = (index % int(matches_.size()) + int(matches_.size())) % int(matches_.size());
    editor_->clearExtraCarets();
    editor_->setTextCursor(matches_[current_]);
    editor_->setSearchMatches(matches_, current_);
    editor_->ensureCursorVisible();
    updateCount();
}

void FindBar::findNext() {
    searchTyped();
    if (isHidden()) open(false, {});
    if (matches_.isEmpty()) return;
    // From the caret, so moving it by hand and pressing F3 goes on from there.
    const int from = editor_->textCursor().selectionEnd();
    // Past the matches kept: the next one is looked for from here.
    if (capped_ && from > matches_.last().selectionStart() && selectFound(from, false)) return;
    int pick = 0;
    for (int i = 0; i < matches_.size(); ++i)
        if (matches_[i].selectionStart() >= from) {
            pick = i;
            break;
        }
    if (current_ >= 0 && matches_[current_].selectionStart() == editor_->textCursor().selectionStart()) pick = current_ + 1;
    select(pick);
}

void FindBar::findPrevious() {
    searchTyped();
    if (isHidden()) open(false, {});
    if (matches_.isEmpty()) return;
    const int from = editor_->textCursor().selectionStart();
    if (capped_ && from > matches_.last().selectionEnd() && selectFound(from, true)) return;
    int pick = int(matches_.size()) - 1;
    for (int i = int(matches_.size()) - 1; i >= 0; --i)
        if (matches_[i].selectionStart() < from) {
            pick = i;
            break;
        }
    select(pick);
}

// The current match becomes the replacement, then on to the next.
void FindBar::replaceOne() {
    searchTyped();
    if (matches_.isEmpty() || editor_->isReadOnly()) return;
    if (current_ < 0 || matches_[current_].selectionStart() != editor_->textCursor().selectionStart()) {
        findNext();
        return;
    }
    const int at = matches_[current_].selectionStart();
    const QString text = replacementFor(matches_[current_]);
    replacing_ = true;
    QTextCursor cursor = matches_[current_];
    cursor.insertText(text);
    replacing_ = false;
    search(false);
    QTextCursor after = editor_->textCursor();
    after.setPosition(at + int(text.size()));
    editor_->setTextCursor(after);
    findNext();
}

// A match past the ones kept, found from the caret (wrapping round), selected.
bool FindBar::selectFound(int from, bool backward) {
    QTextDocument* document = editor_->document();
    QTextDocument::FindFlags how = flags();
    if (backward) how |= QTextDocument::FindBackward;
    QTextCursor found;
    if (regex_->isChecked()) {
        // Over the whole text as search() reads it, so a match across lines is found
        // here too; QTextDocument's own regex search stops at each line.
        const QString text = editor_->toPlainText();
        QRegularExpressionMatchIterator it = pattern().globalMatch(text);
        std::pair<int, int> first{-1, -1}, last{-1, -1}, pick{-1, -1};
        while (it.hasNext()) {
            const QRegularExpressionMatch m = it.next();
            if (m.capturedLength() == 0) continue;
            const std::pair<int, int> span{int(m.capturedStart()), int(m.capturedEnd())};
            if (first.first < 0) first = span;
            if (backward && span.first < from) pick = span;
            if (!backward && span.first >= from) {
                pick = span;
                break;
            }
            last = span;
        }
        if (pick.first < 0) pick = backward ? last : first;  // wrapping round
        if (pick.first < 0) return false;
        found = QTextCursor(document);
        found.setPosition(pick.first);
        found.setPosition(pick.second, QTextCursor::KeepAnchor);
    } else {
        found = document->find(find_->text(), from, how);
        if (found.isNull() || !found.hasSelection()) found = document->find(find_->text(), backward ? document->characterCount() - 1 : 0, how);
        if (found.isNull() || !found.hasSelection()) return false;
    }
    current_ = -1;
    for (int i = 0; i < matches_.size(); ++i)
        if (matches_[i].selectionStart() == found.selectionStart()) current_ = i;
    editor_->clearExtraCarets();
    editor_->setTextCursor(found);
    editor_->setSearchMatches(matches_, current_);
    editor_->ensureCursorVisible();
    updateCount();
    return true;
}

// All of them, one undo step. Every match is found again, past the cap too, and
// replaced from the last up so no position moves before its turn.
void FindBar::replaceAll() {
    searchTyped();
    if (matches_.isEmpty() || editor_->isReadOnly()) return;
    QStringList texts;
    const QList<std::pair<int, int>> all = spans(-1, regex_->isChecked() ? &texts : nullptr);
    if (all.isEmpty()) return;
    if (!editor_->isLarge()) {
        replacing_ = true;
        QTextCursor edit(editor_->document());
        edit.beginEditBlock();
        for (qsizetype i = all.size() - 1; i >= 0; --i) {
            edit.setPosition(all[i].first);
            edit.setPosition(all[i].second, QTextCursor::KeepAnchor);
            edit.insertText(texts.isEmpty() ? replace_->text() : texts[i]);
        }
        edit.endEditBlock();
        replacing_ = false;
        search(false);
        return;
    }
    // A large script has the span from the first match to the last rebuilt as one
    // string and written in one insert: an insert per match took 5 s for 65,000 of
    // them in 5 MB. Folds inside the span open, as they would after a paste.
    const QString text = editor_->toPlainText();
    const int from = all.first().first;
    const int to = all.last().second;
    const int caret = editor_->textCursor().position();
    int caretShift = 0;  // how far the caret moves with the matches before it
    QString rebuilt;
    int at = from;
    for (qsizetype i = 0; i < all.size(); ++i) {
        const QString& with = texts.isEmpty() ? replace_->text() : texts[i];
        rebuilt += QStringView(text).mid(at, all[i].first - at);
        rebuilt += with;
        if (all[i].second <= caret) caretShift += int(with.size()) - (all[i].second - all[i].first);
        at = all[i].second;
    }
    replacing_ = true;
    editor_->clearExtraCarets();
    QTextCursor edit(editor_->document());
    edit.beginEditBlock();
    edit.setPosition(from);
    edit.setPosition(to, QTextCursor::KeepAnchor);
    edit.insertText(rebuilt);
    edit.endEditBlock();
    replacing_ = false;
    // The caret stays where it was in the text, not at the start of the span.
    if (caret > from) {
        QTextCursor back = editor_->textCursor();
        back.setPosition(qBound(0, caret + caretShift, editor_->document()->characterCount() - 1));
        editor_->setTextCursor(back);
    }
    search(false);
}

// The replace field as typed, or with a pattern its groups filled in from this match.
QString FindBar::replacementFor(const QTextCursor& match) const {
    if (!regex_->isChecked()) return replace_->text();
    const QRegularExpressionMatch m = pattern().match(editor_->toPlainText(), match.selectionStart(),
                                                       QRegularExpression::NormalMatch,
                                                       QRegularExpression::AnchorAtOffsetMatchOption);
    return m.hasMatch() ? expand(replace_->text(), m) : replace_->text();
}

QString FindBar::expand(const QString& replacement, const QRegularExpressionMatch& match) {
    QString out;
    for (int i = 0; i < replacement.size(); ++i) {
        const QChar c = replacement[i];
        const QChar next = i + 1 < replacement.size() ? replacement[i + 1] : QChar();
        if (c == u'$' && next == u'$') {
            out += u'$';
            ++i;
        } else if (c == u'\\' && (next == u'n' || next == u't' || next == u'\\')) {
            out += next == u'n' ? QChar(u'\n') : next == u't' ? QChar(u'\t') : QChar(u'\\');
            ++i;
        } else if (c == u'$' && next.isDigit()) {
            out += match.captured(next.digitValue());
            ++i;
        } else {
            out += c;
        }
    }
    return out;
}

void FindBar::updateCount() {
    count_->setToolTip(patternError_);
    if (!patternError_.isEmpty()) count_->setText(tr("Invalid pattern"));
    else if (find_->text().isEmpty()) count_->clear();
    else if (matches_.isEmpty()) count_->setText(tr("No results"));
    else if (capped_ && current_ < 0) count_->setText(tr("%1+ results").arg(QLocale().toString(kMaxMatches)));
    else if (capped_) count_->setText(tr("%1 of %2+").arg(current_ + 1).arg(QLocale().toString(kMaxMatches)));
    else count_->setText(tr("%1 of %2").arg(current_ + 1).arg(matches_.size()));
    replaceOne_->setEnabled(!matches_.isEmpty());
    replaceAll_->setEnabled(!matches_.isEmpty());
}

bool FindBar::eventFilter(QObject* watched, QEvent* event) {
    if ((watched == find_ || watched == replace_) && event->type() == QEvent::KeyPress) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (key->key() == Qt::Key_Escape) {
            close();
            return true;
        }
        if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
            if (watched == replace_) replaceOne();
            else if (key->modifiers() & Qt::ShiftModifier) findPrevious();
            else findNext();
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
