#pragma once

#include <QPlainTextEdit>
#include <QTextCursor>

#include <functional>

#include <QHash>
#include <QMap>

#include "QueryParams.h"
#include "SqlFormat.h"

class QMenu;
class QTimer;
class VimMode;

namespace KSyntaxHighlighting {
class SyntaxHighlighter;
}

// How SQL editors behave, from Settings. Changes apply live.
class EditorOptions : public QObject {
    Q_OBJECT
public:
    static EditorOptions& instance();

    static QList<int> tabSizes() { return {2, 4, 6, 8}; }
    int tabSize() const { return tabSize_; }
    void setTabSize(int size);
    bool insertSpaces() const { return insertSpaces_; }
    void setInsertSpaces(bool spaces);
    // Typing ( [ ' or " adds its closer; typing the closer steps past it.
    bool autoClose() const { return autoClose_; }
    void setAutoClose(bool on);
    bool highlightCurrentLine() const { return highlightLine_; }
    void setHighlightCurrentLine(bool on);
    // Format SQL: keyword case and where commas go.
    rowan::sqlformat::Options formatOptions() const;
    rowan::sqlformat::KeywordCase formatKeywords() const { return formatKeywords_; }
    void setFormatKeywords(rowan::sqlformat::KeywordCase keywords);
    bool leadingCommas() const { return leadingCommas_; }
    void setLeadingCommas(bool leading);
    // Indent type: Standard, Tabular Left or Tabular Right (always 10 spaces).
    rowan::sqlformat::Layout formatLayout() const { return formatLayout_; }
    void setFormatLayout(rowan::sqlformat::Layout layout);

    // Running, from the editor's settings menu: each statement's result in a tab of
    // its own, or all appended in one; whether an error ends the run; what the run
    // button does; whether the results pane shows.
    bool splitResults() const { return splitResults_; }
    void setSplitResults(bool split);
    bool returnOnError() const { return returnOnError_; }
    void setReturnOnError(bool stop);
    bool runAllByDefault() const { return runAllByDefault_; }
    void setRunAllByDefault(bool all);
    bool resultsShown() const { return resultsShown_; }
    void setResultsShown(bool shown);
    // The run bar's row limit, kept per connection: a LIMIT for SELECTs that have none.
    // 0 is No limit. A connection that never picked one gets kDefaultRowLimit,
    // so a stray SELECT on a huge table doesn't make the server keep it all.
    static constexpr int kDefaultRowLimit = 1000;
    static QList<int> rowLimits() { return {0, 100, 300, 500, 1000, 5000, 10000, 50000, 100000, 500000}; }
    int rowLimit(const QString& connection) const;
    void setRowLimit(const QString& connection, int limit);

    // Query parameters, off by default: the format placeholders are
    // written in, and whether they're looked for inside quoted strings too.
    bool queryParams() const { return queryParams_; }
    void setQueryParams(bool on);
    rowan::queryparams::Format paramFormat() const { return paramFormat_; }
    void setParamFormat(rowan::queryparams::Format format);
    bool paramsInStrings() const { return paramsInStrings_; }
    void setParamsInStrings(bool on);
    // The values last given, per connection, offered again next time.
    QHash<QString, QString> paramValues(const QString& connection) const;
    void rememberParamValues(const QString& connection, const QHash<QString, QString>& values);
    void forgetParamValues(const QString& connection, const QStringList& names);

    // Ctrl+= and Ctrl+-: the editor's text size, in px over the data font's.
    int editorZoom() const { return editorZoom_; }
    void setEditorZoom(int px);
    static constexpr int kMinZoom = -6;
    static constexpr int kMaxZoom = 16;
    // Spaces, tabs and line ends drawn faintly.
    bool showInvisibles() const { return showInvisibles_; }
    void setShowInvisibles(bool show);
    // Which key accepts a suggestion. A list that opens unasked (after *, after a
    // JOIN) always takes Tab, so Enter can stay a new line there.
    enum class CompleteKey { EnterOrTab, Enter, Tab };
    CompleteKey completeKey() const { return completeKey_; }
    void setCompleteKey(CompleteKey key);
    // Key binding: the standard one, or Vim's.
    bool vimMode() const { return vimMode_; }
    void setVimMode(bool on);
    // Yank and put through the Windows clipboard (VS Code's useSystemClipboard,
    // Vim's clipboard=unnamed). Off by default, as in all of them.
    bool vimSystemClipboard() const { return vimClipboard_; }
    void setVimSystemClipboard(bool on);
    // Which Ctrl keys are Vim's outside Insert, as DataGrip asks: Ctrl+D and Ctrl+U
    // scroll, or Select Next Occurrence; Ctrl+R redo, or Reload Workspace.
    bool vimTakesScroll() const { return vimScroll_; }
    void setVimTakesScroll(bool on);
    bool vimTakesRedo() const { return vimRedo_; }
    void setVimTakesRedo(bool on);

signals:
    void changed();

private:
    EditorOptions();
    int tabSize_ = 4;
    bool insertSpaces_ = true;
    bool autoClose_ = true;
    bool highlightLine_ = true;
    rowan::sqlformat::KeywordCase formatKeywords_ = rowan::sqlformat::KeywordCase::Upper;
    bool leadingCommas_ = false;
    rowan::sqlformat::Layout formatLayout_ = rowan::sqlformat::Layout::Standard;
    bool queryParams_ = false;
    rowan::queryparams::Format paramFormat_ = rowan::queryparams::Format::Colon;
    bool paramsInStrings_ = false;
    bool splitResults_ = true;
    bool returnOnError_ = false;
    bool runAllByDefault_ = false;
    bool resultsShown_ = true;
    int editorZoom_ = 0;
    bool showInvisibles_ = false;
    CompleteKey completeKey_ = CompleteKey::EnterOrTab;
    bool vimMode_ = false;
    bool vimClipboard_ = false;
    bool vimScroll_ = true;
    bool vimRedo_ = true;
};

// SQL text with highlighting, line numbers and an error marker.
class SqlEditor : public QPlainTextEdit {
    Q_OBJECT
public:
    explicit SqlEditor(QWidget* parent = nullptr);

    // Underlines the line holding this script offset and marks it in the gutter.
    void markError(int offset);
    void clearError();
    int errorLine() const { return errorLine_; }  // 1-based; 0 when clear

    // Lays out the selection, or the statement at the cursor, as one undoable edit.
    void formatSql();   // Beautify (Ctrl+I)
    void uglifySql();   // Uglify (Ctrl+Shift+I): the same text, on one line

    int gutterWidth() const;
    void paintGutter(QPaintEvent* event, QWidget* gutter);
    void gutterClicked(int y);

    // Code folding, from the gutter: a statement over several lines, or a line and
    // the more indented ones under it. Block numbers, first line to last.
    QMap<int, int> foldRegions() const;
    bool isFolded(int blockNumber) const;
    void toggleFold(int blockNumber);
    void foldAll();
    void unfoldAll();
    // The first line of each fold, to keep with a .sql file and fold again when it opens.
    QList<int> foldedLines() const;
    void setFoldedLines(const QList<int>& lines);
    // What the gutter shows beside a line: its number, or with Vim's relativenumber
    // how far it is from the caret's line; nothing with Vim's nonumber.
    QString lineLabel(int blockNumber) const;

    // Multiple carets. The text cursor is the main one; these are the others. Each
    // key is played at every caret in one undo step, so typing, deleting, Enter's
    // indent, auto-close and an accepted suggestion land at all of them.
    QList<QTextCursor> extraCarets() const { return carets_; }
    void setExtraCarets(const QList<QTextCursor>& carets);
    int caretCount() const { return int(carets_.size()) + 1; }
    void clearExtraCarets();
    // True while a key is being played at a caret other than the main one: the
    // completer leaves those steps alone and reacts to the main caret's.
    bool replayingExtraCaret() const { return replayingExtra_; }
    void addCaretAbove();          // Ctrl+Alt+Up
    void addCaretBelow();          // Ctrl+Alt+Down
    void selectNextOccurrence();   // Ctrl+D
    void selectAllOccurrences();   // Ctrl+Shift+L

    void toggleLineComment();      // Ctrl+/
    void toggleBlockComment();     // Ctrl+Alt+/
    void zoomIn();                 // Ctrl+=
    void zoomOut();                // Ctrl+-
    enum class Case { Upper, Lower, Capitalize };
    void transformCase(Case to);   // the selection at each caret, or the word there

    // Find's matches, tinted; the current one is the selection.
    // current is the one picked, tinted stronger so it shows while you type in Find.
    void setSearchMatches(const QList<QTextCursor>& matches, int current = -1);
    QList<QTextCursor> searchMatches() const { return matches_; }

    // A script this long (about half a megabyte) is large, and the editor backs off as
    // VS Code does with large files: work over the whole text waits for a pause in
    // typing, suggestions open only when asked for, and Find caps its matches.
    static constexpr int kLargeText = 500000;
    bool isLarge() const;
    // The text a statement at position can be read from, and where it starts: all of
    // it in an ordinary script; in a long one, the lines out to a ; on either side.
    struct Excerpt {
        QString text;
        int offset = 0;
    };
    Excerpt excerptAround(int position) const;
    QString textBetween(int from, int to) const;  // without copying the whole text

    VimMode* vim() const { return vim_; }
    // Adds the owner's items to the right-click menu, as it opens.
    void setMenuExtender(std::function<void(QMenu*)> extend) { menuExtender_ = std::move(extend); }
    // A key typed as the editor does without Vim: Vim's Insert mode and its . replay.
    void typeKey(QKeyEvent* event);

signals:
    void foldsChanged();  // folded, opened, or gone with an edit
    void runRequested();     // selection, or the statement at the cursor
    void runAllRequested();
    void findRequested(const QString& text);  // Use Selection for Find

protected:
    bool event(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void changeEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void contextMenuEvent(QContextMenuEvent* event) override;

private:
    void applyTheme();
    void refreshMarker();
    void onTextChanged();
    void applyOptions();
    void keepScrollOff();  // Vim's scrolloff: lines kept in view around the caret
    bool autoCloseKey(QKeyEvent* event);
    void indentSelection(bool outdent);
    void singleKey(QKeyEvent* event);      // one caret's worth of a key
    void reformat(const std::function<QString(const QString&)>& change);  // the selection, or the statement
    void playAtCarets(const std::function<void()>& step);  // step runs with each caret as the text cursor
    void normalizeCarets();                // sorted, overlaps merged
    QList<QTextCursor> allCarets() const;  // in document order, main included
    void pasteAtCarets();
    QList<QTextCursor> carets_;
    VimMode* vim_ = nullptr;
    std::function<void(QMenu*)> menuExtender_;
    QList<QTextCursor> matches_;
    int currentMatch_ = -1;
    bool replayingExtra_ = false;
    bool rectSelecting_ = false;           // Alt+drag
    QPoint rectAnchor_;

    void applyFolds();
    void revealCursor();
    QRect foldPill(const QTextBlock& block) const;  // the ⋯ after a folded line, in the viewport
    QWidget* gutter_;
    QList<QTextCursor> folds_;  // the first line of each fold; cursors keep up with edits
    mutable QMap<int, int> regions_;
    mutable bool regionsStale_ = true;
    bool applyingFolds_ = false;
    QTimer* foldTimer_;  // a large script's folds, worked out when typing pauses
    KSyntaxHighlighting::SyntaxHighlighter* highlighter_;
    int errorLine_ = 0;
    QString errorText_;  // the text the error belongs to
    int errorRevision_ = 0;
};

// SQL coloring for a plain document, like the console's, in the editor's theme.
class SqlHighlight : public QObject {
    Q_OBJECT
public:
    explicit SqlHighlight(QTextDocument* document);
    void setEnabled(bool on);
    bool isEnabled() const { return enabled_; }

private:
    void applyTheme();
    QTextDocument* document_;
    KSyntaxHighlighting::SyntaxHighlighter* highlighter_ = nullptr;
    bool enabled_ = false;
};
