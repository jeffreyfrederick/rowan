#include "VimMode.h"

#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QGuiApplication>
#include <QStandardPaths>
#include <QPlainTextEdit>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTextBlock>
#include <QTextDocument>

#include <optional>

#include "SqlEditor.h"

namespace {

// w and b stop where the kind of character changes: blank, word, other.
int charClass(QChar c, bool big) {
    if (c.isSpace() || c.isNull()) return 0;
    if (big) return 1;
    return c.isLetterOrNumber() || c == u'_' ? 1 : 2;
}

bool isEsc(const QKeyEvent* event) {
    return event->key() == Qt::Key_Escape ||
           (event->key() == Qt::Key_BracketLeft && (event->modifiers() & Qt::ControlModifier));
}

// One undo step for everything a command changes.
class EditGroup {
public:
    explicit EditGroup(QTextDocument* document) : cursor_(document) { cursor_.beginEditBlock(); }
    ~EditGroup() { cursor_.endEditBlock(); }

private:
    QTextCursor cursor_;
};

// :s replacement: & and \0 the match, \1 to \9 its groups, \r and \n a new line.
QString expandSubstitute(const QString& replacement, const QRegularExpressionMatch& match) {
    QString out;
    for (int i = 0; i < replacement.size(); ++i) {
        const QChar c = replacement[i];
        const QChar next = i + 1 < replacement.size() ? replacement[i + 1] : QChar();
        if (c == u'&') {
            out += match.captured(0);
        } else if (c == u'\\' && next.isDigit()) {
            out += match.captured(next.digitValue());
            ++i;
        } else if (c == u'\\' && (next == u'r' || next == u'n')) {
            out += u'\n';
            ++i;
        } else if (c == u'\\' && next == u't') {
            out += u'\t';
            ++i;
        } else if (c == u'\\' && !next.isNull()) {
            out += next;  // \& \/ \\ as themselves
            ++i;
        } else {
            out += c;
        }
    }
    return out;
}

}  // namespace

// ---- The settings file ----

VimConfig& VimConfig::instance() {
    static VimConfig config;
    return config;
}

QString VimConfig::path() {
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + QStringLiteral("/rowan.vimrc");
}

VimConfig::VimConfig() : watcher_(new QFileSystemWatcher(this)) {
    // Editors save by replacing the file, so the folder is watched too.
    connect(watcher_, &QFileSystemWatcher::fileChanged, this, &VimConfig::reload);
    connect(watcher_, &QFileSystemWatcher::directoryChanged, this, &VimConfig::reload);
    reload();
}

QString VimConfig::ensureFile() {
    const QString file = path();
    if (!QFileInfo::exists(file)) {
        QDir().mkpath(QFileInfo(file).absolutePath());
        QFile out(file);
        if (out.open(QIODevice::WriteOnly | QIODevice::Text))
            out.write(R"(" Rowan's Vim settings. Saved changes apply at once.
"
" Leave Insert with jk:
"   imap jk <Esc>
" Yank and put through the Windows clipboard:
"   set clipboard=unnamed
" A leader key for your own mappings:
"   let mapleader = ","
"   nmap <Leader>w :w<CR>
)");
    }
    reload();
    return file;
}

// The folder is watched, so anything saved beside the file (the history database
// and its journal) lands here too; only a change to the file itself reads it again.
// Reading it on every one of those dropped mappings loaded by hand, mid-test. The
// text is compared, not the size and time: two saves of the same length inside the
// clock's resolution (2 s on FAT drives) would otherwise look the same.
void VimConfig::reload() {
    const QString file = path();
    QFile in(file);
    const std::optional<QByteArray> text =
        in.open(QIODevice::ReadOnly | QIODevice::Text) ? std::optional<QByteArray>(in.readAll()) : std::nullopt;
    if (text != loaded_) {
        loaded_ = text;
        load(text ? QString::fromUtf8(*text) : QString());
    }
    if (QFileInfo::exists(file) && !watcher_->files().contains(file)) watcher_->addPath(file);
    const QString folder = QFileInfo(file).absolutePath();
    if (QFileInfo::exists(folder) && !watcher_->directories().contains(folder)) watcher_->addPath(folder);
}

bool VimConfig::Key::operator==(const Key& other) const {
    if (!text.isEmpty() && !other.text.isEmpty() && text[0].isPrint() && other.text[0].isPrint() &&
        !(modifiers & Qt::ControlModifier) && !(other.modifiers & Qt::ControlModifier))
        return text == other.text;
    return key == other.key && (modifiers & ~Qt::ShiftModifier & ~Qt::KeypadModifier) ==
                                   (other.modifiers & ~Qt::ShiftModifier & ~Qt::KeypadModifier);
}

// Vim's notation: <Esc> <CR> <Tab> <BS> <Space> <lt> <Leader> <C-x>, and plain characters.
QList<VimConfig::Key> VimConfig::parseKeys(const QString& keys, const QString& leader) {
    QList<Key> out;
    const auto plain = [](QChar c) {
        Key k;
        k.text = QString(c);
        k.key = c.isLetter() ? c.toUpper().unicode() : c.unicode();
        if (c.isUpper()) k.modifiers = Qt::ShiftModifier;
        return k;
    };
    for (int i = 0; i < keys.size(); ++i) {
        const int close = int(keys.indexOf(u'>', i));
        if (keys[i] == u'<' && close > i + 1) {
            const QString name = keys.mid(i + 1, close - i - 1).toLower();
            Key k;
            bool known = true;
            if (name == u"esc") k.key = Qt::Key_Escape, k.text = QStringLiteral("\x1b");
            else if (name == u"cr" || name == u"enter" || name == u"return") k.key = Qt::Key_Return, k.text = QStringLiteral("\r");
            else if (name == u"tab") k.key = Qt::Key_Tab, k.text = QStringLiteral("\t");
            else if (name == u"bs") k.key = Qt::Key_Backspace, k.text = QStringLiteral("\b");
            else if (name == u"space") k = plain(u' '), k.key = Qt::Key_Space;
            else if (name == u"lt") k = plain(u'<');
            else if (name == u"bar") k = plain(u'|');
            else if (name == u"leader") {
                for (const QChar c : leader) out.append(c == u' ' ? Key{Qt::Key_Space, Qt::NoModifier, QStringLiteral(" ")} : plain(c));
                i = close;
                continue;
            } else if (name.size() == 3 && name.startsWith(u"c-")) {
                k.key = name[2].toUpper().unicode();
                k.modifiers = Qt::ControlModifier;
            } else {
                known = false;
            }
            if (known) {
                out.append(k);
                i = close;
                continue;
            }
        }
        out.append(plain(keys[i]));
    }
    return out;
}

void VimConfig::load(const QString& text) {
    normal.clear();
    visual.clear();
    insert.clear();
    clipboard = false;
    options = Options();
    problems.clear();
    QString leader = QStringLiteral("\\");
    const QStringList lines = text.split(u'\n');
    for (int n = 0; n < lines.size(); ++n) {
        const QString line = lines[n].trimmed();
        if (line.isEmpty() || line.startsWith(u'"')) continue;
        const QStringList words = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        const QString command = words.value(0);
        static const QRegularExpression leaderLine(QStringLiteral(R"(^let\s+mapleader\s*=\s*["'](.*)["']$)"));
        if (const QRegularExpressionMatch m = leaderLine.match(line); m.hasMatch()) {
            leader = m.captured(1).replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
            continue;
        }
        if (command == u"set" && words.size() >= 2) {
            QStringList unknown, settings;
            for (const QString& word : words.mid(1)) {
                static const QRegularExpression valued(QStringLiteral("^(\\w+)([+^-]?=)(.*)$"));
                if (const QRegularExpressionMatch m = valued.match(word); m.hasMatch()) {
                    const QString name = m.captured(1), value = m.captured(3);
                    bool ok = false;
                    const int number = value.toInt(&ok);
                    if (name == u"clipboard") clipboard = value.contains(QLatin1String("unnamed")) && m.captured(2) != u"-=";
                    else if ((name == u"scrolloff" || name == u"so") && ok) options.scrollOff = qBound(0, number, 999);
                    else if ((name == u"timeoutlen" || name == u"tm") && ok) options.timeoutLen = qBound(0, number, 10000);
                    else if (QStringList{"tabstop", "ts", "shiftwidth", "sw", "softtabstop", "sts"}.contains(name)) settings.append(word);
                    else unknown.append(word);
                    continue;
                }
                // ignorecase, noignorecase, invignorecase, ignorecase!: on, off, flipped.
                QString name = word;
                int value = 1;
                if (name.endsWith(u'!')) name.chop(1), value = -1;
                else if (name.startsWith(QLatin1String("inv"))) name = name.mid(3), value = -1;
                else if (name.startsWith(QLatin1String("no")) && name != u"number") name = name.mid(2), value = 0;
                bool* flag = nullptr;
                if (name == u"ignorecase" || name == u"ic") flag = &options.ignoreCase;
                else if (name == u"smartcase" || name == u"scs") flag = &options.smartCase;
                else if (name == u"hlsearch" || name == u"hls") flag = &options.hlsearch;
                else if (name == u"incsearch" || name == u"is") flag = &options.incsearch;
                else if (name == u"number" || name == u"nu") flag = &options.number;
                else if (name == u"relativenumber" || name == u"rnu") flag = &options.relativeNumber;
                if (flag) {
                    *flag = value < 0 ? !*flag : value == 1;
                } else if (name == u"expandtab" || name == u"et") {
                    settings.append(word);
                } else {
                    unknown.append(word);
                }
            }
            // Tabs are Settings' own, so the two can't disagree.
            if (!settings.isEmpty())
                problems.append(QStringLiteral("%1: %2 (set in Settings > Editor)").arg(n + 1).arg(settings.join(u' ')));
            if (!unknown.isEmpty()) problems.append(QStringLiteral("%1: set %2").arg(n + 1).arg(unknown.join(u' ')));
            continue;
        }
        static const QStringList mapCommands{"map", "noremap", "nmap", "nnoremap", "vmap", "vnoremap", "xmap",
                                             "xnoremap", "imap", "inoremap"};
        if (mapCommands.contains(command) && words.size() >= 3) {
            const int fromAt = int(line.indexOf(words[1], command.size()));
            const int toAt = int(line.indexOf(words[2], fromAt + words[1].size()));
            const Mapping mapping{parseKeys(words[1], leader), parseKeys(line.mid(toAt).trimmed(), leader)};
            const QChar kind = command[0];
            if (kind == u'n' || kind == u'm') normal.append(mapping);
            if (kind == u'v' || kind == u'x' || kind == u'm') visual.append(mapping);
            if (kind == u'i') insert.append(mapping);
            if (command == u"noremap") {  // map and noremap: Normal and Visual
                normal.append(mapping);
                visual.append(mapping);
            }
            continue;
        }
        problems.append(QStringLiteral("%1: %2").arg(n + 1).arg(line));
    }
    emit changed();
}

VimMode::VimMode(QPlainTextEdit* editor, std::function<void(QKeyEvent*)> typeKey)
    : QObject(editor), editor_(editor), typeKey_(std::move(typeKey)) {}

std::function<qint64()>& VimMode::clock() {
    static std::function<qint64()> now = [] {
        static QElapsedTimer timer;
        if (!timer.isValid()) timer.start();
        return timer.elapsed();
    };
    return now;
}

void VimMode::setEnabled(bool on) {
    if (on == enabled_) return;
    enabled_ = on;
    resetPending();
    commandLine_ = false;
    message_.clear();
    setMode(on ? Mode::Normal : Mode::Insert);
    if (!on) editor_->setCursorWidth(1);
    emit statusChanged();
}

void VimMode::setMode(Mode mode) {
    const Mode was = mode_;
    mode_ = mode;
    // A block caret outside Insert, as in Vim; Qt draws it inverted, so the letter shows.
    // In Visual the editor paints the caret itself, at the moving end.
    const bool visual = mode == Mode::Visual || mode == Mode::VisualLine;
    if (enabled_)
        editor_->setCursorWidth(mode == Mode::Insert ? 1 : visual ? 0 : qMax(1, editor_->fontMetrics().horizontalAdvance(u'M')));
    if (mode == Mode::Normal && (was == Mode::Visual || was == Mode::VisualLine)) {
        QTextCursor c = editor_->textCursor();
        c.setPosition(clampNormal(visualHead_));
        editor_->setTextCursor(c);
    }
    if (auto* sql = qobject_cast<SqlEditor*>(editor_); sql && mode != Mode::Insert) sql->clearExtraCarets();
    emit modeChanged(mode);
    emit statusChanged();
}

bool VimMode::wantsKey(const QKeyEvent* event) const {
    if (!enabled_) return false;
    if (isEsc(event)) return true;
    if (mode_ == Mode::Insert) return false;
    const Qt::KeyboardModifiers mods = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    if (mods == Qt::ControlModifier) {
        const EditorOptions& options = EditorOptions::instance();
        if (event->key() == Qt::Key_R) return options.vimTakesRedo();
        if (event->key() == Qt::Key_D || event->key() == Qt::Key_U) return options.vimTakesScroll();
        return false;
    }
    // Plain keys are commands here, not shortcuts.
    return mods == Qt::NoModifier && !event->text().isEmpty() && event->text()[0].isPrint();
}

QString VimMode::statusText() const {
    if (!enabled_) return {};
    if (commandLine_) return QString(prompt_) + commandText_;
    if (!message_.isEmpty()) return message_;
    QString name;
    switch (mode_) {
    case Mode::Normal: name = tr("NORMAL"); break;
    case Mode::Insert: name = tr("-- INSERT --"); break;
    case Mode::Visual: name = tr("-- VISUAL --"); break;
    case Mode::VisualLine: name = tr("-- VISUAL LINE --"); break;
    }
    return pending_.isEmpty() ? name : name + QStringLiteral("   ") + pending_;
}

void VimMode::message(const QString& text) {
    message_ = text;
    emit statusChanged();
}

// ---- Text ----

QString VimMode::text() const { return editor_->toPlainText(); }

int VimMode::cursorPos() const {
    if (mode_ == Mode::Visual || mode_ == Mode::VisualLine) return visualHead_;
    return editor_->textCursor().position();
}

void VimMode::setCursorPos(int pos, bool keepColumn) {
    const int size = editor_->document()->characterCount() - 1;
    pos = qBound(0, pos, qMax(0, size));
    if (!keepColumn) wantColumn_ = -1;
    if (mode_ == Mode::Visual || mode_ == Mode::VisualLine) {
        visualHead_ = pos;
        showVisual();
        return;
    }
    QTextCursor c = editor_->textCursor();
    c.setPosition(pos);
    editor_->setTextCursor(c);
    editor_->ensureCursorVisible();
}

int VimMode::lineStart(int pos) const { return editor_->document()->findBlock(pos).position(); }

int VimMode::lineEnd(int pos) const {
    const QTextBlock block = editor_->document()->findBlock(pos);
    return block.position() + block.length() - 1;
}

int VimMode::firstNonBlank(int pos) const {
    const QTextBlock block = editor_->document()->findBlock(pos);
    const QString line = block.text();
    int i = 0;
    while (i < line.size() && line[i].isSpace()) ++i;
    return block.position() + qMin(i, qMax(0, int(line.size()) - (i >= line.size() ? 1 : 0)));
}

int VimMode::lineOf(int pos) const { return editor_->document()->findBlock(pos).blockNumber(); }
int VimMode::startOfLine(int line) const { return editor_->document()->findBlockByNumber(line).position(); }
int VimMode::lineCount() const { return editor_->document()->blockCount(); }

int VimMode::clampNormal(int pos) const {
    const int start = lineStart(pos);
    const int end = lineEnd(pos);
    return end > start ? qMin(pos, end - 1) : start;
}

// ---- Keys ----

bool VimMode::handleKey(QKeyEvent* event) {
    if (!enabled_) return false;
    if (!feeding_ && !replaying_ && !commandLine_ && mappedKey(event)) return true;
    const Recorded record{event->key(), event->modifiers(), event->text()};
    if (commandLine_) {
        if (!replaying_) current_.append(record);
        return commandLineKey(event);
    }
    if (mode_ == Mode::Insert) {
        if (isEsc(event)) {
            if (changeInInsert_ && !replaying_) current_.append(record);
            // Leaving Insert, the caret steps back onto the last character typed.
            QTextCursor c = editor_->textCursor();
            if (c.position() > lineStart(c.position())) c.movePosition(QTextCursor::Left);
            c.clearSelection();
            editor_->setTextCursor(c);
            setMode(Mode::Normal);
            if (!undoMarks_.isEmpty() && undoMarks_.last() == editor_->document()->availableUndoSteps())
                undoMarks_.removeLast();  // typed nothing: no change to undo
            if (changeInInsert_) {
                if (!replaying_) lastChange_ = current_;
                changeInInsert_ = false;
            }
            current_.clear();
            return true;
        }
        if (changeInInsert_ && !replaying_) current_.append(record);
        return false;  // the editor types it
    }
    if (!replaying_) current_.append(record);
    message_.clear();
    const bool handled = normalKey(event);
    emit statusChanged();
    return handled;
}

// The settings file's mappings, the way Vim matches them: a key that could start one
// is held until the rest comes, or the mapping times out. In Insert the key is typed
// at once, and taken back if the mapping completes (jk to leave Insert).
bool VimMode::mappedKey(QKeyEvent* event) {
    const VimConfig& config = VimConfig::instance();
    const QList<VimConfig::Mapping>& maps = mode_ == Mode::Insert ? config.insert
                                            : mode_ == Mode::Normal ? config.normal
                                                                    : config.visual;
    if (maps.isEmpty()) return false;
    if (!held_.isEmpty() && heldAt_ >= 0 && clock()() - heldAt_ > config.options.timeoutLen) {
        held_.clear();  // too slow: the held keys were meant as they are
        heldTyped_ = 0;
    }
    QList<VimConfig::Key> keys = held_;
    keys.append({event->key(), event->modifiers(), event->text()});
    bool prefix = false;
    const VimConfig::Mapping* exact = nullptr;
    for (const VimConfig::Mapping& m : maps) {
        if (m.from.size() < keys.size()) continue;
        bool same = true;
        for (int i = 0; i < keys.size() && same; ++i) same = m.from[i] == keys[i];
        if (!same) continue;
        if (m.from.size() == keys.size()) exact = &m;
        else prefix = true;
    }
    if (exact && !prefix) {
        const QList<VimConfig::Key> to = exact->to;
        // Insert typed the held keys already: take them back first.
        for (int i = 0; i < heldTyped_; ++i) editor_->textCursor().deletePreviousChar();
        held_.clear();
        heldTyped_ = 0;
        feed(to);
        emit statusChanged();
        return true;
    }
    if (prefix) {
        held_ = keys;
        heldAt_ = clock()();
        if (mode_ == Mode::Insert) {  // typed now, as Vim shows it, in case it isn't a mapping
            feeding_ = true;
            typeKey_(event);
            feeding_ = false;
            ++heldTyped_;
            return true;
        }
        pending_ += event->text();
        emit statusChanged();
        return true;
    }
    // Not a mapping after all: the held keys go through as they are, then this one.
    const QList<VimConfig::Key> earlier = held_;
    const int typed = heldTyped_;
    held_.clear();
    heldTyped_ = 0;
    if (!earlier.isEmpty() && typed == 0) {
        feeding_ = true;
        for (const VimConfig::Key& k : earlier) {
            QKeyEvent replay(QEvent::KeyPress, k.key, k.modifiers, k.text);
            if (!handleKey(&replay)) typeKey_(&replay);
        }
        feeding_ = false;
    }
    return false;
}

void VimMode::feed(const QList<VimConfig::Key>& keys) {
    feeding_ = true;
    for (const VimConfig::Key& k : keys) {
        QKeyEvent press(QEvent::KeyPress, k.key, k.modifiers, k.text);
        if (!handleKey(&press)) typeKey_(&press);
    }
    feeding_ = false;
}

bool VimMode::usesClipboard() const {
    return EditorOptions::instance().vimSystemClipboard() || VimConfig::instance().clipboard;
}

void VimMode::beginVisualFrom(int anchor, int position) {
    if (!enabled_ || mode_ != Mode::Normal || anchor == position) return;
    visualAnchor_ = anchor;
    visualHead_ = position > anchor ? position - 1 : position;  // on the last character picked
    setMode(Mode::Visual);
    showVisual();
}

void VimMode::leaveVisual() {
    if (mode_ != Mode::Visual && mode_ != Mode::VisualLine) return;
    visualHead_ = editor_->textCursor().position();
    setMode(Mode::Normal);
    resetPending();
}

void VimMode::resetPending() {
    pending_.clear();
    count_ = 0;
    opCount_ = 0;
    operator_ = QChar();
    register_ = QChar();
    awaitRegister_ = false;
    awaitChar_ = QChar();
    textObjectKind_ = QChar();
    gPrefix_ = false;
    if (!changeInInsert_) current_.clear();
}

// A command is done: a change is kept for . unless it goes on into Insert.
void VimMode::finishCommand(bool changed) {
    if (changed && !replaying_) {
        if (mode_ == Mode::Insert) changeInInsert_ = true;
        else lastChange_ = current_;
    }
    if (changed && mode_ != Mode::Insert && !undoMarks_.isEmpty() &&
        undoMarks_.last() == editor_->document()->availableUndoSteps())
        undoMarks_.removeLast();  // nothing changed after all
    resetPending();
    if (mode_ == Mode::Normal) {
        QTextCursor c = editor_->textCursor();
        if (!c.hasSelection() && c.position() != clampNormal(c.position())) {
            c.setPosition(clampNormal(c.position()));
            editor_->setTextCursor(c);
        }
    }
}

void VimMode::markChange() {
    undoMarks_.append(editor_->document()->availableUndoSteps());
    redoMarks_.clear();
}

bool VimMode::normalKey(QKeyEvent* event) {
    const QString typed = event->text();
    QChar c = typed.size() == 1 && typed[0].isPrint() ? typed[0] : QChar();
    const Qt::KeyboardModifiers mods = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier);
    const bool visual = mode_ == Mode::Visual || mode_ == Mode::VisualLine;

    if (isEsc(event)) {
        if (visual) setMode(Mode::Normal);
        resetPending();
        return true;
    }
    if (mods == Qt::ControlModifier) {
        const int key = event->key();
        if (key == Qt::Key_R) {
            redo();
            resetPending();
            return true;
        }
        if (key == Qt::Key_D || key == Qt::Key_U) {
            const int lines = qMax(1, editor_->viewport()->height() / qMax(1, editor_->fontMetrics().lineSpacing()) / 2);
            const int line = qBound(0, lineOf(cursorPos()) + (key == Qt::Key_D ? lines : -lines), lineCount() - 1);
            QScrollBar* bar = editor_->verticalScrollBar();
            bar->setValue(bar->value() + (key == Qt::Key_D ? lines : -lines));
            setCursorPos(firstNonBlank(startOfLine(line)));
            resetPending();
            return true;
        }
        return false;
    }
    if (mods != Qt::NoModifier) return false;

    // Keys without text stand for their letters.
    switch (event->key()) {
    case Qt::Key_Left: c = u'h'; break;
    case Qt::Key_Right: c = u'l'; break;
    case Qt::Key_Up: c = u'k'; break;
    case Qt::Key_Down: c = u'j'; break;
    case Qt::Key_Home: c = u'0'; break;
    case Qt::Key_End: c = u'$'; break;
    case Qt::Key_Backspace: if (awaitChar_.isNull()) c = u'h'; break;
    case Qt::Key_Delete: c = u'x'; break;
    case Qt::Key_Return:
    case Qt::Key_Enter: if (awaitChar_.isNull()) c = u'+'; break;
    default: break;
    }
    if (c.isNull()) return event->key() == Qt::Key_Tab || event->key() == Qt::Key_Backtab;  // no tabbing out
    pending_ += c;

    if (awaitRegister_) {
        register_ = c;
        awaitRegister_ = false;
        return true;
    }
    const int cur = cursorPos();
    const int count = qMax(1, count_) * qMax(1, opCount_);

    // The character after f t F T r.
    if (!awaitChar_.isNull()) {
        const QChar kind = awaitChar_;
        awaitChar_ = QChar();
        if (kind == u'r') {
            const int end = lineEnd(cur);
            if (end - cur < count || visual) {
                resetPending();
                return true;
            }
            markChange();
            {
                EditGroup group(editor_->document());
                QTextCursor at(editor_->document());
                at.setPosition(cur);
                at.setPosition(cur + count, QTextCursor::KeepAnchor);
                at.insertText(QString(count, c));
            }
            setCursorPos(cur + count - 1);
            finishCommand(true);
            return true;
        }
        lastFind_ = kind;
        lastFindTarget_ = c;
        const Motion m = findChar(kind, c, count);
        if (!m.valid()) {
            resetPending();
            return true;
        }
        if (!operator_.isNull()) {
            markChange();
            applyOperator(operator_, qMin(cur, m.pos), qMax(cur, m.pos) + (m.inclusive ? 1 : 0), false);
            finishCommand(true);
        } else {
            setCursorPos(m.pos);
            if (!visual) resetPending();
            else pending_.clear(), count_ = 0;
        }
        return true;
    }

    // A text object: iw aw i( a( i" a"…, after an operator or in Visual.
    if (!textObjectKind_.isNull()) {
        const QChar kind = textObjectKind_;
        textObjectKind_ = QChar();
        int from = 0, to = 0;
        if (!textObject(kind, c, &from, &to)) {
            resetPending();
            return true;
        }
        if (visual) {
            visualAnchor_ = from;
            mode_ = Mode::Visual;
            visualHead_ = qMax(from, to - 1);
            showVisual();
            pending_.clear();
            count_ = 0;
        } else {
            markChange();
            applyOperator(operator_, from, to, false);
            finishCommand(operator_ != u'y');
        }
        return true;
    }

    if (gPrefix_) {
        gPrefix_ = false;
        if (c != u'g') {
            message(tr("Not a Vim command Rowan has: g%1").arg(c));
            resetPending();
            return true;
        }
        c = u'G';  // gg: the same as G, from the top
        const int line = count_ ? qMin(count_, lineCount()) - 1 : 0;
        const Motion m{firstNonBlank(startOfLine(line)), true, false};
        if (!operator_.isNull()) {
            markChange();
            applyOperator(operator_, qMin(cur, m.pos), qMax(cur, m.pos), true);
            finishCommand(operator_ != u'y');
        } else {
            setCursorPos(m.pos);
            if (!visual) resetPending();
            else pending_.clear(), count_ = 0;
        }
        return true;
    }

    // Counts. 0 is a motion unless a count has begun.
    if (c.isDigit() && (c != u'0' || (operator_.isNull() ? count_ > 0 : opCount_ > 0))) {
        int& n = operator_.isNull() ? count_ : opCount_;
        n = qMin(n * 10 + c.digitValue(), 99999);
        return true;
    }
    if (c == u'"' && operator_.isNull()) {
        awaitRegister_ = true;
        return true;
    }

    // Operators.
    if (c == u'd' || c == u'c' || c == u'y' || c == u'>' || c == u'<') {
        if (visual) {
            int from = 0, to = 0;
            visualRange(&from, &to);
            const bool linewise = mode_ == Mode::VisualLine;
            setMode(Mode::Normal);
            if (c != u'y') markChange();
            applyOperator(c, from, to, linewise);
            finishCommand(c != u'y');
            return true;
        }
        if (operator_.isNull()) {
            operator_ = c;
            return true;
        }
        if (operator_ == c) {  // dd cc yy >> <<: whole lines
            const int last = qMin(lineOf(cur) + count - 1, lineCount() - 1);
            if (c != u'y') markChange();
            applyOperator(c, lineStart(cur), startOfLine(last), true);
            finishCommand(c != u'y');
            return true;
        }
        resetPending();
        return true;
    }
    if ((c == u'i' || c == u'a') && (!operator_.isNull() || visual)) {
        textObjectKind_ = c;
        return true;
    }

    // Motions.
    if (c == u'f' || c == u't' || c == u'F' || c == u'T') {
        awaitChar_ = c;
        return true;
    }
    if (c == u'g') {
        gPrefix_ = true;
        return true;
    }
    const Motion m = motion(c, count, !operator_.isNull());
    if (m.valid()) {
        if (!operator_.isNull()) {
            int from = qMin(cur, m.pos);
            int to = qMax(cur, m.pos) + (m.inclusive ? 1 : 0);
            // An exclusive motion ending at a line's start stops at the line before it (dw at a line's end).
            if (!m.linewise && !m.inclusive && to > from && to == lineStart(to) && lineOf(to) > lineOf(from) &&
                text().mid(from, to - from).trimmed().size() > 0)
                to = lineEnd(to - 1);
            if (operator_ != u'y') markChange();
            applyOperator(operator_, from, to, m.linewise);
            finishCommand(operator_ != u'y');
        } else {
            const bool vertical = c == u'j' || c == u'k';
            setCursorPos(m.pos, vertical);
            if (!visual) resetPending();
            else pending_.clear(), count_ = 0;
        }
        return true;
    }
    if (!operator_.isNull()) {  // an operator, then something that isn't a motion
        resetPending();
        return true;
    }

    // Actions.
    const QChar reg = register_;
    switch (c.unicode()) {
    case 'i':
    case 'a':
    case 'I':
    case 'A': {
        if (visual) break;
        markChange();
        const bool empty = lineEnd(cur) == lineStart(cur);
        const int at = c == u'i' ? cur : c == u'a' ? (empty ? cur : cur + 1) : c == u'I' ? firstNonBlank(cur) : lineEnd(cur);
        enterInsert(at);
        finishCommand(true);
        return true;
    }
    case 'o':
    case 'O':
        if (visual) {
            if (c == u'o') {  // the other end of the selection
                std::swap(visualAnchor_, visualHead_);
                showVisual();
            }
            pending_.clear();
            return true;
        }
        markChange();
        openLine(c == u'O');
        finishCommand(true);
        return true;
    case 'v':
    case 'V': {
        const Mode want = c == u'v' ? Mode::Visual : Mode::VisualLine;
        if (mode_ == want) {
            setMode(Mode::Normal);
        } else {
            if (!visual) {
                visualAnchor_ = cur;
                visualHead_ = cur;
            }
            setMode(want);
            showVisual();
        }
        pending_.clear();
        count_ = 0;
        return true;
    }
    case 'x':
    case 'X':
    case 's': {
        if (visual) {
            int from = 0, to = 0;
            visualRange(&from, &to);
            const bool linewise = mode_ == Mode::VisualLine;
            setMode(Mode::Normal);
            markChange();
            applyOperator(c == u's' ? u'c' : u'd', from, to, linewise);
            finishCommand(true);
            return true;
        }
        const int start = lineStart(cur), end = lineEnd(cur);
        const int from = c == u'X' ? qMax(start, cur - count) : cur;
        const int to = c == u'X' ? cur : qMin(end, cur + count);
        if (from == to && c != u's') {
            resetPending();
            return true;
        }
        markChange();
        register_ = reg;
        applyOperator(c == u's' ? u'c' : u'd', from, to, false);
        finishCommand(true);
        return true;
    }
    case 'S':
    case 'C':
    case 'D':
    case 'Y': {
        if (visual) break;
        const bool whole = c == u'S' || c == u'Y';
        const int last = qMin(lineOf(cur) + count - 1, lineCount() - 1);
        if (c != u'Y') markChange();
        if (whole) applyOperator(c == u'S' ? u'c' : u'y', lineStart(cur), startOfLine(last), true);
        else applyOperator(c == u'C' ? u'c' : u'd', cur, lineEnd(startOfLine(last)), false);
        finishCommand(c != u'Y');
        return true;
    }
    case 'p':
    case 'P': {
        markChange();
        if (visual) {  // the selection becomes the register's text
            int from = 0, to = 0;
            visualRange(&from, &to);
            const Register keep = registers_.value(reg.isNull() ? u'"' : reg);
            const bool linewise = mode_ == Mode::VisualLine;
            setMode(Mode::Normal);
            {
                EditGroup group(editor_->document());
                deleteRange(from, to);
                QString value = keep.text;
                if (keep.linewise && !linewise && value.endsWith(u'\n')) value.chop(1);
                QTextCursor at(editor_->document());
                at.setPosition(from);
                at.insertText(value);
            }
            setCursorPos(from);
        } else {
            put(c == u'P', count);
        }
        finishCommand(true);
        return true;
    }
    case 'u':
        if (visual) {
            int from = 0, to = 0;
            visualRange(&from, &to);
            setMode(Mode::Normal);
            markChange();
            applyOperator(u'u', from, to, false);
            finishCommand(true);
            return true;
        }
        undo();
        resetPending();
        return true;
    case 'U':
        if (visual) {
            int from = 0, to = 0;
            visualRange(&from, &to);
            setMode(Mode::Normal);
            markChange();
            applyOperator(u'U', from, to, false);
            finishCommand(true);
            return true;
        }
        break;
    case '~': {
        int from = cur, to = qMin(lineEnd(cur), cur + count);
        if (visual) {
            visualRange(&from, &to);
            setMode(Mode::Normal);
        }
        if (from == to) {
            resetPending();
            return true;
        }
        markChange();
        applyOperator(u'~', from, to, false);
        if (!visual) setCursorPos(qMin(to, lineEnd(cur) - 1));
        finishCommand(true);
        return true;
    }
    case 'J': {
        int n = qMax(2, count);
        if (visual) {
            int from = 0, to = 0;
            visualRange(&from, &to);
            n = qMax(2, lineOf(qMax(from, to - 1)) - lineOf(from) + 1);
            setMode(Mode::Normal);
            setCursorPos(from);
        }
        markChange();
        joinLines(n);
        finishCommand(true);
        return true;
    }
    case 'r':
        awaitChar_ = u'r';
        return true;
    case '.': {
        if (lastChange_.isEmpty() || visual) {
            resetPending();
            return true;
        }
        const QList<Recorded> keys = lastChange_;
        const int times = qMax(1, count_);
        resetPending();
        replaying_ = true;
        for (int i = 0; i < times; ++i)
            for (const Recorded& r : keys) {
                QKeyEvent replay(QEvent::KeyPress, r.key, r.modifiers, r.text);
                if (!handleKey(&replay)) typeKey_(&replay);
            }
        replaying_ = false;
        if (mode_ == Mode::Insert) setMode(Mode::Normal);
        current_.clear();
        return true;
    }
    case ':':
    case '/':
    case '?':
        commandLine_ = true;
        prompt_ = c;
        searchStart_ = cursorPos();
        commandText_.clear();
        pending_.clear();
        emit statusChanged();
        return true;
    default:
        break;
    }
    resetPending();
    return true;  // not a command: Vim ignores it, and so does the text
}

bool VimMode::commandLineKey(QKeyEvent* event) {
    const bool searching = prompt_ == u'/' || prompt_ == u'?';
    const auto backToStart = [this] {
        QTextCursor c = editor_->textCursor();
        c.setPosition(searchStart_);
        editor_->setTextCursor(c);
    };
    if (isEsc(event)) {
        commandLine_ = false;
        if (searching && VimConfig::instance().options.incsearch) backToStart();
        resetPending();
    } else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
        commandLine_ = false;
        runCommandLine();
    } else if (event->key() == Qt::Key_Backspace) {
        if (commandText_.isEmpty()) {
            commandLine_ = false;
            resetPending();
        } else {
            commandText_.chop(1);
        }
    } else if (!event->text().isEmpty() && event->text()[0].isPrint()) {
        commandText_ += event->text();
    }
    // incsearch: the caret shows the first match as the pattern is typed.
    if (commandLine_ && searching && VimConfig::instance().options.incsearch && operator_.isNull()) {
        backToStart();
        if (!commandText_.isEmpty()) {
            const Motion m = search(commandText_, prompt_ == u'/', 1, searchStart_, true);
            if (m.valid()) {
                QTextCursor c = editor_->textCursor();
                c.setPosition(m.pos);
                editor_->setTextCursor(c);
                editor_->ensureCursorVisible();
            }
        }
    }
    emit statusChanged();
    return true;
}

void VimMode::runCommandLine() {
    const QString line = commandText_;
    if (prompt_ == u'/' || prompt_ == u'?') {
        if (!line.isEmpty()) {
            lastSearch_ = line;
            lastSearchForward_ = prompt_ == u'/';
        }
        const Motion m = search(lastSearch_, lastSearchForward_, qMax(1, count_), searchStart_);
        if (m.valid()) {
            const int cur = cursorPos();
            if (!operator_.isNull()) {
                markChange();
                applyOperator(operator_, qMin(cur, m.pos), qMax(cur, m.pos), false);
                finishCommand(operator_ != u'y');
                return;
            }
            setCursorPos(m.pos);
        }
        resetPending();
        return;
    }
    const QString command = line.trimmed();
    resetPending();
    bool isNumber = false;
    const int number = command.toInt(&isNumber);
    if (isNumber) {
        setCursorPos(firstNonBlank(startOfLine(qBound(1, number, lineCount()) - 1)));
        return;
    }
    if (command == u"noh" || command == u"nohlsearch") {
        clearHighlight();
        return;
    }
    // :w saves the tab's file, asking where when it has none, as VS Code's Vim does.
    if (command == u"w" || command == u"w!" || command == u"write") {
        emit writeRequested();
        return;
    }
    // :s and :%s, with any delimiter: s/pattern/replacement/flags.
    static const QRegularExpression substitute(QStringLiteral("^(%)?s(\\W)(.*)$"));
    const QRegularExpressionMatch sub = substitute.match(command);
    if (sub.hasMatch()) {
        const QChar delim = sub.captured(2)[0];
        QStringList parts{QString()};
        const QString rest = sub.captured(3);
        for (int i = 0; i < rest.size(); ++i) {
            if (rest[i] == u'\\' && i + 1 < rest.size() && rest[i + 1] == delim) {
                parts.last() += delim;
                ++i;
            } else if (rest[i] == delim && parts.size() < 3) {
                parts.append(QString());
            } else {
                parts.last() += rest[i];
            }
        }
        const QString pattern = parts.value(0).isEmpty() ? lastSearch_ : parts.value(0);
        const QString replacement = parts.value(1);
        const QString flags = parts.value(2);
        QRegularExpression::PatternOptions options = caseFor(pattern);
        if (flags.contains(u'i')) options |= QRegularExpression::CaseInsensitiveOption;
        if (flags.contains(u'I')) options &= ~QRegularExpression::CaseInsensitiveOption;
        const QRegularExpression re(pattern, options);
        if (!re.isValid() || pattern.isEmpty()) {
            message(tr("Invalid pattern: %1").arg(pattern));
            return;
        }
        const bool all = flags.contains(u'g');
        const int first = sub.captured(1).isEmpty() ? lineOf(cursorPos()) : 0;
        const int last = sub.captured(1).isEmpty() ? first : lineCount() - 1;
        markChange();
        int changed = 0;
        {
            EditGroup group(editor_->document());
            for (int n = last; n >= first; --n) {  // bottom up, so line numbers hold
                const QTextBlock block = editor_->document()->findBlockByNumber(n);
                const QString before = block.text();
                QString after;
                int at = 0;
                QRegularExpressionMatchIterator it = re.globalMatch(before);
                bool any = false;
                while (it.hasNext()) {
                    const QRegularExpressionMatch m = it.next();
                    after += before.mid(at, m.capturedStart() - at) + expandSubstitute(replacement, m);
                    at = int(m.capturedEnd());
                    any = true;
                    if (!all) break;
                }
                if (!any) continue;
                after += before.mid(at);
                QTextCursor edit(block);
                edit.movePosition(QTextCursor::EndOfBlock, QTextCursor::KeepAnchor);
                edit.insertText(after);
                ++changed;
            }
        }
        if (!changed) {
            undoMarks_.removeLast();
            message(tr("Pattern not found: %1").arg(pattern));
        } else {
            setCursorPos(firstNonBlank(startOfLine(qMin(last, lineCount() - 1))));
        }
        return;
    }
    message(tr("Not an editor command: %1").arg(command));
}

// ---- Motions ----

VimMode::Motion VimMode::motion(QChar key, int count, bool forOperator) {
    const int cur = cursorPos();
    const int start = lineStart(cur), end = lineEnd(cur);
    switch (key.unicode()) {
    case 'h': return {qMax(start, cur - count)};
    case 'l': return {qMin(forOperator ? end : qMax(start, end - 1), cur + count)};
    case ' ': return {qMin(forOperator ? end : qMax(start, end - 1), cur + count)};
    case 'j':
    case 'k':
    case '+':
    case '-': {
        const int down = key == u'j' || key == u'+' ? count : -count;
        const int line = lineOf(cur) + down;
        if (line < 0 || line >= lineCount()) return {};
        const int lineStartPos = startOfLine(line);
        if (key == u'+' || key == u'-') return {firstNonBlank(lineStartPos), true};
        if (wantColumn_ < 0) wantColumn_ = cur - start;
        const int length = lineEnd(lineStartPos) - lineStartPos;
        return {lineStartPos + qMin(wantColumn_, qMax(0, length - 1)), true};
    }
    case '0': return {start};
    case '^': return {firstNonBlank(cur)};
    case '$': {
        const int line = qMin(lineOf(cur) + count - 1, lineCount() - 1);
        const int s = startOfLine(line), e = lineEnd(s);
        return {qMax(s, e - 1), false, true};
    }
    case 'G': {
        const int line = count_ ? qMin(count_, lineCount()) - 1 : lineCount() - 1;
        return {firstNonBlank(startOfLine(line)), true};
    }
    case 'w':
    case 'W':
    case 'b':
    case 'B':
    case 'e':
    case 'E': return wordMotion(key, count, forOperator);
    case ';':
    case ',': {
        if (lastFind_.isNull()) return {};
        QChar kind = lastFind_;
        if (key == u',') kind = kind == u'f' ? u'F' : kind == u'F' ? u'f' : kind == u't' ? u'T' : u't';
        return findChar(kind, lastFindTarget_, count);
    }
    case '%': return matchBracket();
    case '{':
    case '}': {
        const bool forward = key == u'}';
        int line = lineOf(cur);
        const int step = forward ? 1 : -1;
        const auto inside = [this](int l) { return l >= 0 && l < lineCount(); };
        const auto blank = [&](int l) { return inside(l) && editor_->document()->findBlockByNumber(l).text().trimmed().isEmpty(); };
        for (int n = 0; n < count; ++n) {
            // Off the blank line it's on, if any; then through the paragraph to the next blank.
            while (blank(line)) line += step;
            while (inside(line) && !blank(line)) line += step;
        }
        if (line < 0) return {0};
        if (line >= lineCount()) return {qMax(0, editor_->document()->characterCount() - 1)};
        return {startOfLine(line)};
    }
    case 'n':
    case 'N':
        if (lastSearch_.isEmpty()) return {};
        return search(lastSearch_, key == u'n' ? lastSearchForward_ : !lastSearchForward_, count);
    case '*':
    case '#': {
        QTextCursor word(editor_->document());
        word.setPosition(cur);
        word.select(QTextCursor::WordUnderCursor);
        const QString name = word.selectedText();
        if (name.isEmpty() || charClass(name[0], false) != 1) return {};
        lastSearch_ = QStringLiteral("\\b%1\\b").arg(QRegularExpression::escape(name));
        lastSearchForward_ = key == u'*';
        return search(lastSearch_, lastSearchForward_, count, word.selectionStart());  // from the word's start
    }
    default: return {};
    }
}

VimMode::Motion VimMode::wordMotion(QChar key, int count, bool forOperator) {
    const QString s = text();
    const int n = int(s.size());
    const bool big = key.isUpper();
    int p = cursorPos();
    const QChar k = key.toLower();
    // The end of the next word: e once.
    const auto toEnd = [&] {
        if (p < n) ++p;
        while (p < n && s[p].isSpace()) ++p;
        const int cls = p < n ? charClass(s[p], big) : 0;
        while (p + 1 < n && charClass(s[p + 1], big) == cls && cls) ++p;
    };
    // cw on a word changes to its end, as Vim does: this word's end, even when the
    // caret is already on it (a one-letter word), then on to the next words' ends.
    if (k == u'w' && forOperator && operator_ == u'c' && p < n && !s[p].isSpace()) {
        const int cls = charClass(s[p], big);
        while (p + 1 < n && charClass(s[p + 1], big) == cls) ++p;
        for (int i = 1; i < count; ++i) toEnd();
        return {qMin(p, qMax(0, n - 1)), false, true};
    }
    for (int i = 0; i < count; ++i) {
        if (k == u'w') {
            const int cls = p < n ? charClass(s[p], big) : 0;
            if (cls) while (p < n && charClass(s[p], big) == cls) ++p;
            while (p < n && s[p].isSpace()) {
                if (s[p] == u'\n' && p + 1 < n && s[p + 1] == u'\n') {  // an empty line is a word
                    ++p;
                    break;
                }
                if (forOperator && s[p] == u'\n' && i == count - 1) break;  // dw at a line's end stops there
                ++p;
            }
        } else if (k == u'e') {
            toEnd();
        } else {  // b
            if (p > 0) --p;
            while (p > 0 && s[p].isSpace()) --p;
            const int cls = charClass(s[p], big);
            while (p > 0 && charClass(s[p - 1], big) == cls && cls) --p;
        }
    }
    p = qBound(0, p, n);
    if (k == u'e') return {qMin(p, qMax(0, n - 1)), false, true};
    if (!forOperator && k == u'w' && p >= n) p = qMax(0, n - 1);
    return {p};
}

VimMode::Motion VimMode::findChar(QChar kind, QChar target, int count) {
    const int cur = cursorPos();
    const int start = lineStart(cur), end = lineEnd(cur);
    const QString s = text();
    int p = cur;
    const bool forward = kind == u'f' || kind == u't';
    for (int i = 0; i < count; ++i) {
        int q = p + (forward ? 1 : -1);
        // t and T don't stop at the character right beside them on a repeat.
        if ((kind == u't' && q < end && s[q] == target && i == 0 && lastFind_ == kind && p + 1 < end && s[p + 1] == target)) ++q;
        while (q >= start && q < end && s[q] != target) q += forward ? 1 : -1;
        if (q < start || q >= end) return {};
        p = q;
    }
    if (kind == u't') return {p - 1, false, true};
    if (kind == u'T') return {p + 1};
    return {p, false, kind == u'f'};
}

VimMode::Motion VimMode::matchBracket() {
    const QString s = text();
    const int cur = cursorPos();
    const int end = lineEnd(cur);
    static const QString open = QStringLiteral("([{"), close = QStringLiteral(")]}");
    int p = cur;
    while (p < end && !open.contains(s[p]) && !close.contains(s[p])) ++p;
    if (p >= end) return {};
    const bool forward = open.contains(s[p]);
    const QChar from = s[p];
    const QChar to = forward ? close[open.indexOf(from)] : open[close.indexOf(from)];
    int depth = 0;
    for (int q = p; q >= 0 && q < s.size(); q += forward ? 1 : -1) {
        if (s[q] == from) ++depth;
        else if (s[q] == to && --depth == 0) return {q, false, true};
    }
    return {};
}

bool VimMode::textObject(QChar kind, QChar object, int* from, int* to) {
    const QString s = text();
    const int cur = cursorPos();
    const bool inner = kind == u'i';
    if (object == u'w' || object == u'W') {
        const bool big = object == u'W';
        const int cls = charClass(cur < s.size() ? s[cur] : QChar(), big);
        int a = cur, b = cur;
        const auto same = [&](int i) { return i >= 0 && i < s.size() && s[i] != u'\n' && charClass(s[i], big) == cls; };
        while (same(a - 1)) --a;
        while (same(b)) ++b;
        if (!inner) {  // with the space after it, or before it when there's none after
            int c = b;
            while (c < s.size() && (s[c] == u' ' || s[c] == u'\t')) ++c;
            if (c > b) b = c;
            else
                while (a > 0 && (s[a - 1] == u' ' || s[a - 1] == u'\t')) --a;
        }
        *from = a;
        *to = b;
        return b > a;
    }
    if (object == u'"' || object == u'\'' || object == u'`') {
        const int start = lineStart(cur), end = lineEnd(cur);
        // The pair around the caret, or the first one after it on the line.
        QList<int> quotes;
        for (int i = start; i < end; ++i)
            if (s[i] == object && (i == start || s[i - 1] != u'\\')) quotes.append(i);
        for (int i = 0; i + 1 < quotes.size(); i += 2)
            if (quotes[i + 1] >= cur) {
                *from = inner ? quotes[i] + 1 : quotes[i];
                *to = inner ? quotes[i + 1] : quotes[i + 1] + 1;
                return true;
            }
        return false;
    }
    QChar open, close;
    if (object == u'(' || object == u')' || object == u'b') open = u'(', close = u')';
    else if (object == u'[' || object == u']') open = u'[', close = u']';
    else if (object == u'{' || object == u'}' || object == u'B') open = u'{', close = u'}';
    else if (object == u'<' || object == u'>') open = u'<', close = u'>';
    else return false;
    int depth = 0, a = -1;
    for (int i = cur; i >= 0; --i) {
        if (s[i] == close && i != cur) ++depth;
        else if (s[i] == open) {
            if (depth == 0) {
                a = i;
                break;
            }
            --depth;
        }
    }
    if (a < 0) return false;
    depth = 0;
    for (int i = a; i < s.size(); ++i) {
        if (s[i] == open) ++depth;
        else if (s[i] == close && --depth == 0) {
            *from = inner ? a + 1 : a;
            *to = inner ? i : i + 1;
            return true;
        }
    }
    return false;
}

// ignorecase, and smartcase's exception: a capital letter in the pattern means it.
QRegularExpression::PatternOptions VimMode::caseFor(const QString& pattern) const {
    QRegularExpression::PatternOptions out = QRegularExpression::UseUnicodePropertiesOption;
    const VimConfig::Options& o = VimConfig::instance().options;
    if (!o.ignoreCase) return out;
    if (o.smartCase) {
        for (int i = 0; i < pattern.size(); ++i) {
            if (pattern[i] == u'\\') {
                ++i;  // \S and \W are classes, not capitals
                continue;
            }
            if (pattern[i].isUpper()) return out;
        }
    }
    return out | QRegularExpression::CaseInsensitiveOption;
}

void VimMode::clearHighlight() {
    if (auto* sql = qobject_cast<SqlEditor*>(editor_)) sql->setSearchMatches({});
}

VimMode::Motion VimMode::search(const QString& pattern, bool forward, int count, int from, bool quiet) {
    const QRegularExpression re(pattern, QRegularExpression::MultilineOption | caseFor(pattern));
    if (!re.isValid()) {
        if (!quiet) message(tr("Invalid pattern: %1").arg(pattern));
        return {};
    }
    const QString s = text();
    QList<int> hits;
    QList<QTextCursor> lit;  // for hlsearch
    QRegularExpressionMatchIterator it = re.globalMatch(s);
    while (it.hasNext()) {
        const QRegularExpressionMatch m = it.next();
        if (m.capturedLength() > 0 || hits.isEmpty() || hits.last() != m.capturedStart()) hits.append(int(m.capturedStart()));
        if (m.capturedLength() > 0) {
            QTextCursor at(editor_->document());
            at.setPosition(int(m.capturedStart()));
            at.setPosition(int(m.capturedEnd()), QTextCursor::KeepAnchor);
            lit.append(at);
        }
    }
    if (!quiet && VimConfig::instance().options.hlsearch)
        if (auto* sql = qobject_cast<SqlEditor*>(editor_)) sql->setSearchMatches(lit);
    if (hits.isEmpty()) {
        if (!quiet) message(tr("Pattern not found: %1").arg(pattern));
        return {};
    }
    int p = from >= 0 ? from : cursorPos();
    for (int i = 0; i < count; ++i) {
        int next = -1;
        if (forward) {
            for (int h : hits)
                if (h > p) {
                    next = h;
                    break;
                }
            if (next < 0) next = hits.first();  // round from the bottom to the top
        } else {
            for (int j = int(hits.size()) - 1; j >= 0; --j)
                if (hits[j] < p) {
                    next = hits[j];
                    break;
                }
            if (next < 0) next = hits.last();
        }
        p = next;
    }
    return {p};
}

// ---- Changes ----

void VimMode::yank(QChar reg, const QString& value, bool linewise) {
    const Register r{value, linewise};
    registers_.insert(u'"', r);
    if (reg.isLetter()) registers_.insert(reg.toLower(), r);
    // "+ always; every yank and delete too with clipboard=unnamed or the setting.
    if (reg == u'+' || reg == u'*' || (reg.isNull() && usesClipboard())) QGuiApplication::clipboard()->setText(value);
}

void VimMode::deleteRange(int from, int to) {
    QTextCursor c(editor_->document());
    c.setPosition(from);
    c.setPosition(to, QTextCursor::KeepAnchor);
    c.removeSelectedText();
}

void VimMode::applyOperator(QChar op, int from, int to, bool linewise) {
    QTextDocument* document = editor_->document();
    const QString s = text();
    const int size = int(s.size());
    if (linewise) {  // whole lines, from the line holding from to the one holding to
        const int firstLine = lineOf(from), lastLine = lineOf(qMax(from, to));
        from = startOfLine(firstLine);
        to = lineEnd(startOfLine(lastLine));
        if (op == u'>' || op == u'<') {
            indentLines(firstLine, lastLine, op == u'<');
            setCursorPos(firstNonBlank(startOfLine(firstLine)));
            return;
        }
        QString value = s.mid(from, to - from) + u'\n';
        if (op == u'y') {
            yank(register_, value, true);
            return;
        }
        yank(register_, value, true);
        EditGroup group(document);
        if (op == u'c') {  // the lines become one, empty but for the first one's indent
            const QString line = document->findBlockByNumber(firstLine).text();
            int indent = 0;
            while (indent < line.size() && line[indent].isSpace()) ++indent;
            deleteRange(from, to);
            QTextCursor at(document);
            at.setPosition(from);
            at.insertText(line.left(indent));
            enterInsert(from + indent);
            return;
        }
        // d: take the line break with them; the last line takes the one before it.
        if (to < size) ++to;
        else if (from > 0) --from;
        deleteRange(from, to);
        setCursorPos(firstNonBlank(qMin(from + (from > 0 && to >= size ? 1 : 0), qMax(0, document->characterCount() - 1))));
        return;
    }
    from = qBound(0, from, size);
    to = qBound(from, to, size);
    const QString value = s.mid(from, to - from);
    switch (op.unicode()) {
    case 'y':
        yank(register_, value, false);
        setCursorPos(from);
        return;
    case 'd': {
        yank(register_, value, false);
        EditGroup group(document);
        deleteRange(from, to);
        setCursorPos(from);
        return;
    }
    case 'c': {
        yank(register_, value, false);
        {
            EditGroup group(document);
            deleteRange(from, to);
        }
        enterInsert(from);
        return;
    }
    case '>':
    case '<':
        indentLines(lineOf(from), lineOf(qMax(from, to - 1)), op == u'<');
        setCursorPos(firstNonBlank(from));
        return;
    case 'u':
    case 'U':
    case '~': {
        QString changed = value;
        for (QChar& ch : changed) ch = op == u'u' ? ch.toLower() : op == u'U' ? ch.toUpper() : (ch.isUpper() ? ch.toLower() : ch.toUpper());
        EditGroup group(document);
        QTextCursor c(document);
        c.setPosition(from);
        c.setPosition(to, QTextCursor::KeepAnchor);
        c.insertText(changed);
        setCursorPos(from);
        return;
    }
    default: return;
    }
}

void VimMode::put(bool before, int count) {
    const QChar reg = register_.isNull() ? u'"' : register_;
    Register r = registers_.value(reg);
    // The clipboard's text, from anywhere: "+, or any put when Vim shares the clipboard.
    if (reg == u'+' || reg == u'*' || (register_.isNull() && usesClipboard())) {
        const QString clip = QGuiApplication::clipboard()->text();
        if (clip != r.text) {  // what Rowan yanked keeps its line-wise mark
            r.text = clip;
            r.linewise = clip.endsWith(u'\n');
        }
    }
    if (r.text.isEmpty()) return;
    QTextDocument* document = editor_->document();
    const int cur = cursorPos();
    QString value;
    for (int i = 0; i < count; ++i) value += r.text;
    EditGroup group(document);
    QTextCursor at(document);
    if (r.linewise) {
        int pos = before ? lineStart(cur) : lineEnd(cur) + 1;
        if (pos > document->characterCount() - 1) {  // below the last line: it needs a break first
            at.setPosition(document->characterCount() - 1);
            value.chop(1);
            at.insertText(u'\n' + value);
            pos = lineEnd(cur) + 1;
        } else {
            at.setPosition(pos);
            at.insertText(value);
        }
        setCursorPos(firstNonBlank(pos));
        return;
    }
    const bool empty = lineEnd(cur) == lineStart(cur);
    const int pos = before || empty ? cur : cur + 1;
    at.setPosition(pos);
    at.insertText(value);
    setCursorPos(pos + int(value.size()) - 1);
}

void VimMode::indentLines(int first, int last, bool outdent) {
    const EditorOptions& options = EditorOptions::instance();
    const QString unit = options.insertSpaces() ? QString(options.tabSize(), u' ') : QStringLiteral("\t");
    EditGroup group(editor_->document());
    for (int n = first; n <= last; ++n) {
        const QTextBlock block = editor_->document()->findBlockByNumber(n);
        QTextCursor at(block);
        const QString line = block.text();
        if (!outdent) {
            if (!line.isEmpty()) at.insertText(unit);
            continue;
        }
        int remove = 0;
        if (line.startsWith(u'\t')) remove = 1;
        else
            while (remove < options.tabSize() && remove < line.size() && line[remove] == u' ') ++remove;
        at.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, remove);
        at.removeSelectedText();
    }
}

void VimMode::joinLines(int count) {
    QTextDocument* document = editor_->document();
    const int line = lineOf(cursorPos());
    int spaceAt = -1;
    EditGroup group(document);
    for (int i = 1; i < count && line + 1 < lineCount(); ++i) {
        const QTextBlock block = document->findBlockByNumber(line);
        const QTextBlock next = block.next();
        const QString nextText = next.text();
        int lead = 0;
        while (lead < nextText.size() && nextText[lead].isSpace()) ++lead;
        QTextCursor at(document);
        int end = block.position() + block.length() - 1;
        // Trailing blanks on this line go too, so there's one space between.
        while (end > block.position() && document->characterAt(end - 1).isSpace()) --end;
        at.setPosition(end);
        at.setPosition(next.position() + lead, QTextCursor::KeepAnchor);
        const bool space = lead < nextText.size() && nextText[lead] != u')' && end > block.position();
        at.insertText(space ? QStringLiteral(" ") : QString());
        spaceAt = end;
    }
    if (spaceAt >= 0) setCursorPos(spaceAt);
}

void VimMode::openLine(bool above) {
    QTextDocument* document = editor_->document();
    const int cur = cursorPos();
    const QString line = document->findBlock(cur).text();
    int indent = 0;
    while (indent < line.size() && line[indent].isSpace()) ++indent;
    const QString lead = line.left(indent);
    int pos = 0;
    {
        EditGroup group(document);
        QTextCursor at(document);
        if (above) {
            const int start = lineStart(cur);  // before the break moves things down
            at.setPosition(start);
            at.insertText(lead + u'\n');
            pos = start + indent;
        } else {
            at.setPosition(lineEnd(cur));
            at.insertText(u'\n' + lead);
            pos = at.position();
        }
    }
    enterInsert(pos);
}

void VimMode::enterInsert(int at) {
    setMode(Mode::Insert);
    QTextCursor c = editor_->textCursor();
    c.setPosition(qBound(0, at, editor_->document()->characterCount() - 1));
    editor_->setTextCursor(c);
}

// u takes back a whole change: everything one command did, Insert's typing included.
void VimMode::undo() {
    QTextDocument* document = editor_->document();
    if (!document->isUndoAvailable()) {
        message(tr("Already at oldest change"));
        return;
    }
    const int before = document->availableUndoSteps();
    if (undoMarks_.isEmpty() || undoMarks_.last() >= before) {
        if (!undoMarks_.isEmpty()) undoMarks_.removeLast();
        editor_->undo();
    } else {
        const int target = undoMarks_.takeLast();
        while (document->availableUndoSteps() > target && document->isUndoAvailable()) editor_->undo();
    }
    redoMarks_.append(before);
    QTextCursor c = editor_->textCursor();
    c.clearSelection();
    c.setPosition(clampNormal(c.position()));
    editor_->setTextCursor(c);
}

void VimMode::redo() {
    QTextDocument* document = editor_->document();
    if (!document->isRedoAvailable()) {
        message(tr("Already at newest change"));
        return;
    }
    const int before = document->availableUndoSteps();
    if (redoMarks_.isEmpty()) {
        editor_->redo();
    } else {
        const int target = redoMarks_.takeLast();
        while (document->availableUndoSteps() < target && document->isRedoAvailable()) editor_->redo();
    }
    undoMarks_.append(before);
    QTextCursor c = editor_->textCursor();
    c.clearSelection();
    c.setPosition(clampNormal(c.position()));
    editor_->setTextCursor(c);
}

// The selection, end not included; Visual Line takes whole lines with their breaks.
void VimMode::visualRange(int* from, int* to) const {
    const int a = qMin(visualAnchor_, visualHead_), b = qMax(visualAnchor_, visualHead_);
    if (mode_ == Mode::VisualLine) {
        *from = lineStart(a);
        *to = lineEnd(b);
        return;
    }
    *from = a;
    *to = qMin(b + 1, qMax(0, editor_->document()->characterCount() - 1));
}

void VimMode::showVisual() {
    int from = 0, to = 0;
    visualRange(&from, &to);
    QTextCursor c(editor_->document());
    // The caret sits at the end the motions move.
    if (visualHead_ < visualAnchor_) {
        c.setPosition(to);
        c.setPosition(from, QTextCursor::KeepAnchor);
    } else {
        c.setPosition(from);
        c.setPosition(to, QTextCursor::KeepAnchor);
    }
    editor_->setTextCursor(c);
    editor_->ensureCursorVisible();
}
