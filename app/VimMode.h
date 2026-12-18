#pragma once

#include <QElapsedTimer>
#include <QHash>
#include <QKeyEvent>
#include <QObject>
#include <QRegularExpression>
#include <QString>

#include <functional>
#include <optional>

class QFileSystemWatcher;
class QPlainTextEdit;

// The Vim settings file (rowan.vimrc in Rowan's data folder), as DataGrip has
// .ideavimrc and Beekeeper Studio .beekeeper.vimrc. Read once for every editor,
// and again when it's saved. It takes:
//   imap jk <Esc>            (and nmap, vmap, xmap, map, and their noremap forms)
//   let mapleader = ","      (then <Leader> in a mapping)
//   set clipboard=unnamed    (or unnamedplus: yank and put use the Windows clipboard)
//   set ignorecase smartcase hlsearch incsearch number relativenumber
//   set scrolloff=5 timeoutlen=500   (no..., inv..., ...! and Vim's short names too)
//   " a comment
class VimConfig : public QObject {
    Q_OBJECT
public:
    static VimConfig& instance();
    static QString path();
    // Writes a commented starting file if there's none yet, then returns its path.
    QString ensureFile();
    void load(const QString& text);  // for tests, and what reading the file calls
    void reload();

    struct Key {
        int key = 0;
        Qt::KeyboardModifiers modifiers;
        QString text;
        bool operator==(const Key& other) const;
    };
    struct Mapping {
        QList<Key> from;
        QList<Key> to;
    };
    QList<Mapping> normal, visual, insert;
    bool clipboard = false;   // set clipboard=unnamed
    // Vim's defaults when the file doesn't say, with incsearch on as in Vim 8's defaults.
    struct Options {
        bool ignoreCase = false;
        bool smartCase = false;
        bool hlsearch = false;
        bool incsearch = true;
        bool number = true;
        bool relativeNumber = false;
        int scrollOff = 0;
        int timeoutLen = 1000;
    } options;
    QStringList problems;     // lines it didn't understand, for Settings to show

    static QList<Key> parseKeys(const QString& keys, const QString& leader);

signals:
    void changed();

private:
    VimConfig();
    QFileSystemWatcher* watcher_;
    std::optional<QByteArray> loaded_;  // the file as last read; none when it couldn't be
};

// Vim key bindings for an editor (Settings > Editor > Key binding). Normal,
// Insert, Visual and Visual Line modes; counts, registers, motions, operators and
// text objects; . repeats the last change; u undoes a whole change; / ? n N * #
// search; :N, :s and :%s on the command line. Insert mode is the editor's own
// typing, so auto-close, indent and suggestions work there as usual.
class VimMode : public QObject {
    Q_OBJECT
public:
    enum class Mode { Normal, Insert, Visual, VisualLine };

    // typeKey types a key the way the editor would without Vim, for Insert mode
    // and for replaying a change with .
    VimMode(QPlainTextEdit* editor, std::function<void(QKeyEvent*)> typeKey);

    void setEnabled(bool on);
    bool isEnabled() const { return enabled_; }
    Mode mode() const { return mode_; }
    // The milliseconds mappings time out by (timeoutlen); tests set a clock of their own.
    static std::function<qint64()>& clock();
    // True when the key is Vim's, not a window shortcut's: Ctrl+D, Ctrl+U and Ctrl+R
    // outside Insert, Ctrl+[ always, and Esc.
    bool wantsKey(const QKeyEvent* event) const;
    // Takes the key, or returns false to leave it to the editor (most keys in Insert).
    bool handleKey(QKeyEvent* event);

    // "NORMAL", "-- INSERT --", what's typed so far, or the command line.
    QString statusText() const;
    QString registerText(QChar name) const { return registers_.value(name).text; }
    // A selection made with the mouse in Normal is Visual, as in IdeaVim; a click ends it.
    void beginVisualFrom(int anchor, int position);
    void leaveVisual();
    // In Visual, where the caret is drawn: the end the motions move, not the selection's end.
    int visualCaret() const { return mode_ == Mode::Visual || mode_ == Mode::VisualLine ? visualHead_ : -1; }

signals:
    void statusChanged();
    void modeChanged(VimMode::Mode mode);
    void writeRequested();  // :w, which saves the tab's .sql file

private:
    struct Register {
        QString text;
        bool linewise = false;
    };
    struct Motion {
        int pos = -1;
        bool linewise = false;
        bool inclusive = false;
        bool valid() const { return pos >= 0; }
    };
    struct Recorded {
        int key;
        Qt::KeyboardModifiers modifiers;
        QString text;
    };

    void setMode(Mode mode);
    bool mappedKey(QKeyEvent* event);  // the settings file's mappings, before anything else
    void feed(const QList<VimConfig::Key>& keys);
    bool usesClipboard() const;
    bool normalKey(QKeyEvent* event);
    bool commandLineKey(QKeyEvent* event);
    void runCommandLine();
    void resetPending();
    void finishCommand(bool changed);
    void message(const QString& text);

    // Text helpers, over the editor's plain text.
    QString text() const;
    int cursorPos() const;
    void setCursorPos(int pos, bool keepColumn = false);
    int lineStart(int pos) const;
    int lineEnd(int pos) const;   // the \n, or the end of the text
    int firstNonBlank(int pos) const;
    int lineOf(int pos) const;
    int startOfLine(int line) const;
    int lineCount() const;
    int clampNormal(int pos) const;  // on a character, not past the line's end

    Motion motion(QChar key, int count, bool forOperator);
    Motion wordMotion(QChar key, int count, bool forOperator);
    Motion findChar(QChar kind, QChar target, int count);
    Motion matchBracket();
    bool textObject(QChar kind, QChar object, int* from, int* to);
    // From the caret unless given; quiet for incsearch's preview: no message, no highlight.
    Motion search(const QString& pattern, bool forward, int count, int from = -1, bool quiet = false);
    QRegularExpression::PatternOptions caseFor(const QString& pattern) const;  // ignorecase and smartcase
    void clearHighlight();

    void applyOperator(QChar op, int from, int to, bool linewise);
    void yank(QChar reg, const QString& value, bool linewise);
    void put(bool before, int count);
    void deleteRange(int from, int to);
    void indentLines(int first, int last, bool outdent);
    void joinLines(int count);
    void openLine(bool above);
    void enterInsert(int at);
    void markChange();
    void undo();
    void redo();
    void visualRange(int* from, int* to) const;
    void showVisual();

    QPlainTextEdit* editor_;
    std::function<void(QKeyEvent*)> typeKey_;
    bool enabled_ = false;
    Mode mode_ = Mode::Normal;
    int visualAnchor_ = 0;
    int visualHead_ = 0;   // the end of the selection the motions move
    int wantColumn_ = -1;  // j and k keep the column they started from

    // The command being typed.
    QString pending_;     // as typed, for the status line
    int count_ = 0;
    int opCount_ = 0;     // a count after the operator: d3w
    QChar operator_;      // d c y > <
    QChar register_;      // after "
    bool awaitRegister_ = false;
    QChar awaitChar_;     // f t F T r: the next key is a character
    QChar textObjectKind_;  // i or a after an operator, or in Visual
    bool gPrefix_ = false;
    QChar lastFind_;      // f t F T, for ; and ,
    QChar lastFindTarget_;

    // : / ? lines.
    bool commandLine_ = false;
    QChar prompt_;
    QString commandText_;
    QString lastSearch_;
    bool lastSearchForward_ = true;
    QString message_;

    QHash<QChar, Register> registers_;

    // . and u.
    QList<Recorded> current_;      // the keys of the command in progress
    QList<Recorded> lastChange_;
    bool changeInInsert_ = false;  // the change goes on through Insert, until Esc
    bool replaying_ = false;
    QList<int> undoMarks_;         // undo steps before each change
    QList<int> redoMarks_;

    // Mappings: keys held while they could still be the start of one.
    QList<VimConfig::Key> held_;
    int heldTyped_ = 0;            // in Insert, held keys were typed and come out again on a match
    qint64 heldAt_ = -1;           // clock() when the first held key came
    bool feeding_ = false;         // a mapping's own keys aren't mapped again
    int searchStart_ = 0;          // where / began, for incsearch to come back to
};
