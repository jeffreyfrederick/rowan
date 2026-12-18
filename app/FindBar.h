#pragma once

#include <QRegularExpression>
#include <QTextDocument>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;
class SqlEditor;

namespace uikit {
class IconButton;
class SearchField;
}

// Find (Ctrl+F) and Find and Replace (Ctrl+H) over an editor: every match tinted,
// the current one selected, "3 of 12" beside the field.
class FindBar : public QWidget {
    Q_OBJECT
public:
    explicit FindBar(SqlEditor* editor, QWidget* parent = nullptr);

    // The selection fills the field when it's on one line.
    void openFind(const QString& text = {});
    void openReplace(const QString& text = {});
    void findNext();      // F3, Enter
    void findPrevious();  // Shift+F3, Shift+Enter
    void replaceOne();
    void replaceAll();
    void close();

    int matchCount() const { return int(matches_.size()); }
    bool isCapped() const { return capped_; }  // more matches than are kept and tinted
    int currentMatch() const { return current_; }  // 0-based; -1 when none is picked
    uikit::SearchField* findField() const { return find_; }
    QLineEdit* replaceField() const { return replace_; }
    uikit::IconButton* caseButton() const { return case_; }
    uikit::IconButton* wordButton() const { return word_; }
    uikit::IconButton* regexButton() const { return regex_; }
    bool isPatternValid() const { return patternError_.isEmpty(); }
    // A regex replacement: $1 to $9 for the groups, $0 for the whole match, $$ for a $,
    // and \n, \t, \\ for a line break, a tab and a backslash.
    static QString expand(const QString& replacement, const QRegularExpressionMatch& match);
    bool isReplacing() const;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void open(bool replace, const QString& text);
    void search(bool moveToNearest);
    void select(int index);
    bool selectFound(int from, bool backward);
    QList<std::pair<int, int>> spans(int limit, QStringList* replacements = nullptr) const;
    void updateCount();
    QTextDocument::FindFlags flags() const;
    QRegularExpression pattern() const;
    QString replacementFor(const QTextCursor& match) const;

    SqlEditor* editor_;
    uikit::SearchField* find_;
    QLabel* count_;
    uikit::IconButton* case_;
    uikit::IconButton* word_;
    uikit::IconButton* regex_;
    QString patternError_;
    uikit::IconButton* previous_;
    uikit::IconButton* next_;
    uikit::IconButton* close_;
    QWidget* replaceRow_;
    QLineEdit* replace_;
    QPushButton* replaceOne_;
    QPushButton* replaceAll_;
    QList<QTextCursor> matches_;
    bool capped_ = false;
    QTimer* researchTimer_ = nullptr;  // a large script searches again when typing pauses
    QTimer* typingTimer_ = nullptr;    // and searches what's typed in the field once it pauses
    void searchTyped();                // that search now, when it's still waiting, without moving
    int current_ = -1;
    bool replacing_ = false;  // our own edits don't search again midway
};
