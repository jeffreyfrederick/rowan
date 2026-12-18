#include "SqlEditor.h"

#include "ActionRegistry.h"

#include <definition.h>
#include <repository.h>
#include <syntaxhighlighter.h>
#include <theme.h>

#include <QClipboard>
#include <QContextMenuEvent>
#include <QEvent>
#include <QGuiApplication>
#include <QHash>
#include <QKeyEvent>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollBar>
#include <QSettings>
#include <QPolygonF>
#include <QSet>
#include <QTextBlock>
#include <QTimer>

#include <climits>

#include "SqlScript.h"
#include "VimMode.h"
#include "uikit/EdgeFade.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr qreal kMatchAlpha = 0.35;         // find's other matches, a soft yellow
constexpr qreal kCurrentMatchAlpha = 0.8;   // and the one it's on
constexpr int kGutterPad = metric::s8;
constexpr int kFoldColumn = metric::s12;  // the chevrons, right of the numbers
constexpr qreal kChevron = 3.5;           // half a chevron's width
constexpr qreal kFoldPillAlpha = 0.6;     // the ⋯ pill, a soft tint of the tertiary text
constexpr int kMinDigits = 3;
constexpr qreal kErrorRowAlpha = 0.18;
constexpr int kErrorBarWidth = 3;
constexpr int kFoldDelayMs = 400;       // a large script's folds wait this long after typing stops
constexpr int kWholeTextBelow = 65536;  // shorter scripts are read whole for a statement
constexpr int kExcerptLines = 500;      // a long one, this many lines each way at most
const QString kDefinition = QStringLiteral("Rowan PostgreSQL");
const QString kTabSizeKey = QStringLiteral("editor/tabSize");
const QString kSpacesKey = QStringLiteral("editor/insertSpaces");
const QString kAutoCloseKey = QStringLiteral("editor/autoClose");
const QString kHighlightKey = QStringLiteral("editor/highlightCurrentLine");
const QString kFormatKeywordsKey = QStringLiteral("editor/formatKeywords");
const QString kLeadingCommasKey = QStringLiteral("editor/leadingCommas");

// Openers and the closer each one gets.
QChar closerFor(QChar opener) {
    switch (opener.unicode()) {
    case '(': return u')';
    case '[': return u']';
    case '\'': return u'\'';
    case '"': return u'"';
    default: return {};
    }
}

KSyntaxHighlighting::Repository& repository() {
    static KSyntaxHighlighting::Repository repo;
    return repo;
}

// A line already hidden by one of these folds.
bool isFoldedIn(const QList<QTextCursor>& folds, const QMap<int, int>& regions, int line) {
    for (const QTextCursor& fold : folds) {
        const int start = fold.block().blockNumber();
        if (line > start && line <= regions.value(start)) return true;
    }
    return false;
}

class Gutter : public QWidget {
public:
    explicit Gutter(SqlEditor* editor) : QWidget(editor), editor_(editor) {}
    QSize sizeHint() const override { return {editor_->gutterWidth(), 0}; }

protected:
    void paintEvent(QPaintEvent* event) override { editor_->paintGutter(event, this); }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() == Qt::LeftButton) editor_->gutterClicked(qRound(event->position().y()));
    }

private:
    SqlEditor* editor_;
};

}  // namespace

EditorOptions& EditorOptions::instance() {
    static EditorOptions options;
    return options;
}

EditorOptions::EditorOptions() {
    QSettings settings;
    const int size = settings.value(kTabSizeKey, 4).toInt();
    tabSize_ = tabSizes().contains(size) ? size : 4;
    insertSpaces_ = settings.value(kSpacesKey, true).toBool();
    autoClose_ = settings.value(kAutoCloseKey, true).toBool();
    highlightLine_ = settings.value(kHighlightKey, true).toBool();
    const int keywords = settings.value(kFormatKeywordsKey, 0).toInt();
    if (keywords >= 0 && keywords <= int(rowan::sqlformat::KeywordCase::Keep))
        formatKeywords_ = rowan::sqlformat::KeywordCase(keywords);
    leadingCommas_ = settings.value(kLeadingCommasKey, false).toBool();
    const int layout = settings.value(QStringLiteral("editor/formatLayout"), 0).toInt();
    if (layout >= 0 && layout <= int(rowan::sqlformat::Layout::TabularRight)) formatLayout_ = rowan::sqlformat::Layout(layout);
    queryParams_ = settings.value(QStringLiteral("editor/queryParams"), false).toBool();
    const int format = settings.value(QStringLiteral("editor/paramFormat"), 0).toInt();
    if (format >= 0 && format <= int(rowan::queryparams::Format::DoubleBraces)) paramFormat_ = rowan::queryparams::Format(format);
    paramsInStrings_ = settings.value(QStringLiteral("editor/paramsInStrings"), false).toBool();
    splitResults_ = settings.value(QStringLiteral("editor/splitResults"), true).toBool();
    returnOnError_ = settings.value(QStringLiteral("editor/returnOnError"), false).toBool();
    runAllByDefault_ = settings.value(QStringLiteral("editor/runAllByDefault"), false).toBool();
    resultsShown_ = settings.value(QStringLiteral("editor/resultsShown"), true).toBool();
    editorZoom_ = qBound(kMinZoom, settings.value(QStringLiteral("editor/zoom"), 0).toInt(), kMaxZoom);
    showInvisibles_ = settings.value(QStringLiteral("editor/showInvisibles"), false).toBool();
    const int complete = settings.value(QStringLiteral("editor/completeKey"), 0).toInt();
    completeKey_ = complete >= 0 && complete <= int(CompleteKey::Tab) ? CompleteKey(complete) : CompleteKey::EnterOrTab;
    vimMode_ = settings.value(QStringLiteral("editor/vimMode"), false).toBool();
    vimClipboard_ = settings.value(QStringLiteral("editor/vimClipboard"), false).toBool();
    vimScroll_ = settings.value(QStringLiteral("editor/vimScroll"), true).toBool();
    vimRedo_ = settings.value(QStringLiteral("editor/vimRedo"), true).toBool();
}

void EditorOptions::setVimSystemClipboard(bool on) {
    if (on == vimClipboard_) return;
    vimClipboard_ = on;
    QSettings().setValue(QStringLiteral("editor/vimClipboard"), on);
    emit changed();
}

void EditorOptions::setVimTakesScroll(bool on) {
    if (on == vimScroll_) return;
    vimScroll_ = on;
    QSettings().setValue(QStringLiteral("editor/vimScroll"), on);
    emit changed();
}

void EditorOptions::setVimTakesRedo(bool on) {
    if (on == vimRedo_) return;
    vimRedo_ = on;
    QSettings().setValue(QStringLiteral("editor/vimRedo"), on);
    emit changed();
}

void EditorOptions::setVimMode(bool on) {
    if (on == vimMode_) return;
    vimMode_ = on;
    QSettings().setValue(QStringLiteral("editor/vimMode"), on);
    emit changed();
}

void EditorOptions::setEditorZoom(int px) {
    px = qBound(kMinZoom, px, kMaxZoom);
    if (px == editorZoom_) return;
    editorZoom_ = px;
    QSettings().setValue(QStringLiteral("editor/zoom"), px);
    emit changed();
}

void EditorOptions::setShowInvisibles(bool show) {
    if (show == showInvisibles_) return;
    showInvisibles_ = show;
    QSettings().setValue(QStringLiteral("editor/showInvisibles"), show);
    emit changed();
}

void EditorOptions::setCompleteKey(CompleteKey key) {
    if (key == completeKey_) return;
    completeKey_ = key;
    QSettings().setValue(QStringLiteral("editor/completeKey"), int(key));
    emit changed();
}

void EditorOptions::setSplitResults(bool split) {
    if (split == splitResults_) return;
    splitResults_ = split;
    QSettings().setValue(QStringLiteral("editor/splitResults"), split);
    emit changed();
}

void EditorOptions::setReturnOnError(bool stop) {
    if (stop == returnOnError_) return;
    returnOnError_ = stop;
    QSettings().setValue(QStringLiteral("editor/returnOnError"), stop);
    emit changed();
}

void EditorOptions::setRunAllByDefault(bool all) {
    if (all == runAllByDefault_) return;
    runAllByDefault_ = all;
    QSettings().setValue(QStringLiteral("editor/runAllByDefault"), all);
    emit changed();
}

void EditorOptions::setResultsShown(bool shown) {
    if (shown == resultsShown_) return;
    resultsShown_ = shown;
    QSettings().setValue(QStringLiteral("editor/resultsShown"), shown);
    emit changed();
}

int EditorOptions::rowLimit(const QString& connection) const {
    bool ok = false;
    const int limit = QSettings().value(QStringLiteral("editor/rowLimit/") + connection).toInt(&ok);
    return ok && rowLimits().contains(limit) ? limit : kDefaultRowLimit;
}

// Saved even when it matches the default, so a pick stays a pick if the default moves.
void EditorOptions::setRowLimit(const QString& connection, int limit) {
    if (!rowLimits().contains(limit)) return;
    const QString key = QStringLiteral("editor/rowLimit/") + connection;
    QSettings settings;
    const bool same = settings.contains(key) && limit == rowLimit(connection);
    if (same) return;
    const bool changes = limit != rowLimit(connection);
    settings.setValue(key, limit);
    if (changes) emit changed();
}

rowan::sqlformat::Options EditorOptions::formatOptions() const {
    rowan::sqlformat::Options options;
    options.keywords = formatKeywords_;
    options.commas = leadingCommas_ ? rowan::sqlformat::Commas::Leading : rowan::sqlformat::Commas::Trailing;
    options.indent = insertSpaces_ ? tabSize_ : 4;
    options.layout = formatLayout_;
    return options;
}

void EditorOptions::setQueryParams(bool on) {
    if (on == queryParams_) return;
    queryParams_ = on;
    QSettings().setValue(QStringLiteral("editor/queryParams"), on);
    emit changed();
}

void EditorOptions::setParamFormat(rowan::queryparams::Format format) {
    if (format == paramFormat_) return;
    paramFormat_ = format;
    QSettings().setValue(QStringLiteral("editor/paramFormat"), int(format));
    emit changed();
}

void EditorOptions::setParamsInStrings(bool on) {
    if (on == paramsInStrings_) return;
    paramsInStrings_ = on;
    QSettings().setValue(QStringLiteral("editor/paramsInStrings"), on);
    emit changed();
}

QHash<QString, QString> EditorOptions::paramValues(const QString& connection) const {
    QHash<QString, QString> out;
    const QVariantMap saved = QSettings().value(QStringLiteral("editor/paramValues/") + connection).toMap();
    for (auto it = saved.begin(); it != saved.end(); ++it) out.insert(it.key(), it.value().toString());
    return out;
}

void EditorOptions::rememberParamValues(const QString& connection, const QHash<QString, QString>& values) {
    QVariantMap saved = QSettings().value(QStringLiteral("editor/paramValues/") + connection).toMap();
    for (auto it = values.begin(); it != values.end(); ++it) saved.insert(it.key(), it.value());
    QSettings().setValue(QStringLiteral("editor/paramValues/") + connection, saved);
}

void EditorOptions::forgetParamValues(const QString& connection, const QStringList& names) {
    QVariantMap saved = QSettings().value(QStringLiteral("editor/paramValues/") + connection).toMap();
    for (const QString& name : names) saved.remove(name);
    if (saved.isEmpty()) QSettings().remove(QStringLiteral("editor/paramValues/") + connection);
    else QSettings().setValue(QStringLiteral("editor/paramValues/") + connection, saved);
}

void EditorOptions::setFormatLayout(rowan::sqlformat::Layout layout) {
    if (layout == formatLayout_) return;
    formatLayout_ = layout;
    QSettings().setValue(QStringLiteral("editor/formatLayout"), int(layout));
    emit changed();
}

void EditorOptions::setFormatKeywords(rowan::sqlformat::KeywordCase keywords) {
    if (keywords == formatKeywords_) return;
    formatKeywords_ = keywords;
    QSettings().setValue(kFormatKeywordsKey, int(keywords));
    emit changed();
}

void EditorOptions::setLeadingCommas(bool leading) {
    if (leading == leadingCommas_) return;
    leadingCommas_ = leading;
    QSettings().setValue(kLeadingCommasKey, leading);
    emit changed();
}

void EditorOptions::setTabSize(int size) {
    if (!tabSizes().contains(size) || size == tabSize_) return;
    tabSize_ = size;
    QSettings().setValue(kTabSizeKey, size);
    emit changed();
}

void EditorOptions::setInsertSpaces(bool spaces) {
    if (spaces == insertSpaces_) return;
    insertSpaces_ = spaces;
    QSettings().setValue(kSpacesKey, spaces);
    emit changed();
}

void EditorOptions::setAutoClose(bool on) {
    if (on == autoClose_) return;
    autoClose_ = on;
    QSettings().setValue(kAutoCloseKey, on);
    emit changed();
}

void EditorOptions::setHighlightCurrentLine(bool on) {
    if (on == highlightLine_) return;
    highlightLine_ = on;
    QSettings().setValue(kHighlightKey, on);
    emit changed();
}

SqlEditor::SqlEditor(QWidget* parent)
    : QPlainTextEdit(parent),
      gutter_(new Gutter(this)),
      foldTimer_(new QTimer(this)),
      highlighter_(new KSyntaxHighlighting::SyntaxHighlighter(document())) {
    vim_ = new VimMode(this, [this](QKeyEvent* event) { typeKey(event); });
    setFrameShape(QFrame::NoFrame);
    setLineWrapMode(QPlainTextEdit::NoWrap);
    applyOptions();
    setPlaceholderText(tr("Write SQL here. Ctrl+Enter runs it."));
    highlighter_->setDefinition(repository().definitionForName(kDefinition));
    applyTheme();

    connect(this, &QPlainTextEdit::blockCountChanged, this,
            [this] { setViewportMargins(gutterWidth(), 0, 0, 0); });
    connect(this, &QPlainTextEdit::updateRequest, this, [this](const QRect& rect, int dy) {
        if (dy) gutter_->scroll(0, dy);
        else gutter_->update(0, rect.y(), gutter_->width(), rect.height());
    });
    connect(this, &QPlainTextEdit::textChanged, this, &SqlEditor::onTextChanged);
    foldTimer_->setSingleShot(true);
    foldTimer_->setInterval(kFoldDelayMs);
    connect(foldTimer_, &QTimer::timeout, this, [this] {
        foldRegions();
        if (!folds_.isEmpty()) applyFolds();
        gutter_->update();
    });
    connect(document(), &QTextDocument::contentsChange, this, [this] {
        if (applyingFolds_) return;
        regionsStale_ = true;
        // Reading a large script for its folds on every key is what made typing in it slow.
        if (isLarge()) foldTimer_->start();
        else if (!folds_.isEmpty()) applyFolds();
    });
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &SqlEditor::revealCursor);
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &SqlEditor::applyTheme);
    connect(&uikit::Theme::instance(), &uikit::Theme::metricsChanged, this, &SqlEditor::applyOptions);
    connect(&EditorOptions::instance(), &EditorOptions::changed, this, &SqlEditor::applyOptions);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &SqlEditor::refreshMarker);
    connect(this, &QPlainTextEdit::cursorPositionChanged, this, &SqlEditor::keepScrollOff);
    connect(&VimConfig::instance(), &VimConfig::changed, this, &SqlEditor::applyOptions);
    setViewportMargins(gutterWidth(), 0, 0, 0);
    uikit::EdgeFade::install(this, Token::BgWindow);
}

// Font, tab stops and the current-line tint follow Settings.
void SqlEditor::applyOptions() {
    QFont text = uikit::font(FontRole::Code);
    if (const int zoom = EditorOptions::instance().editorZoom(); zoom != 0) {
        const qreal px = uikit::Theme::instance().codePx();
        text.setPointSizeF(text.pointSizeF() * (px + zoom) / px);
    }
    setFont(text);
    QTextOption option = document()->defaultTextOption();
    QTextOption::Flags flags = option.flags() & ~(QTextOption::ShowTabsAndSpaces | QTextOption::ShowLineAndParagraphSeparators);
    if (EditorOptions::instance().showInvisibles())
        flags |= QTextOption::ShowTabsAndSpaces | QTextOption::ShowLineAndParagraphSeparators;
    option.setFlags(flags);
    document()->setDefaultTextOption(option);
    vim_->setEnabled(!isReadOnly() && EditorOptions::instance().vimMode());
    setTabStopDistance(fontMetrics().horizontalAdvance(QLatin1Char(' ')) * EditorOptions::instance().tabSize());
    setViewportMargins(gutterWidth(), 0, 0, 0);
    const QRect area = contentsRect();
    gutter_->setGeometry(area.left(), area.top(), gutterWidth(), area.height());
    refreshMarker();
    // An editor that isn't focused, empty but for its placeholder, has no relayout to
    // repaint it: a new text size showed only in the focused pane.
    viewport()->update();
}

void SqlEditor::applyTheme() {
    const QString name = uikit::Theme::instance().isDark() ? QStringLiteral("Rowan Dark")
                                                           : QStringLiteral("Rowan Light");
    highlighter_->setTheme(repository().theme(name));
    highlighter_->rehighlight();
    refreshMarker();  // its tint comes from the theme
}

// Rehighlighting reports a change too, so compare the text itself; a large script's
// revision says it instead, without copying it on every key.
void SqlEditor::onTextChanged() {
    if (!errorLine_) return;
    if (isLarge() ? document()->revision() != errorRevision_ : toPlainText() != errorText_) clearError();
}

bool SqlEditor::isLarge() const { return document()->characterCount() > kLargeText; }

namespace {
// The line's last code is a ;, read past quotes and a trailing -- comment, so
// "SELECT o.id -- note;" doesn't end there. A comment or $$ body that began on an
// earlier line can't be seen from here.
bool endsStatement(const QString& line) {
    QChar last;
    QChar quote;
    for (qsizetype i = 0; i < line.size(); ++i) {
        const QChar c = line[i];
        if (!quote.isNull()) {
            if (c == quote) quote = QChar();
            continue;
        }
        if (c == u'\'' || c == u'"') {
            quote = c;
            last = c;
        } else if (c == u'-' && i + 1 < line.size() && line[i + 1] == u'-') {
            break;
        } else if (!c.isSpace()) {
            last = c;
        }
    }
    return quote.isNull() && last == u';';
}
}  // namespace

SqlEditor::Excerpt SqlEditor::excerptAround(int position) const {
    if (document()->characterCount() < kWholeTextBelow) return {toPlainText(), 0};
    const QTextBlock at = document()->findBlock(position);
    QTextBlock first = at;
    for (int n = 0; n < kExcerptLines && first.previous().isValid() && !endsStatement(first.previous().text()); ++n)
        first = first.previous();
    QTextBlock last = at;
    for (int n = 0; n < kExcerptLines && last.next().isValid() && !endsStatement(last.text()); ++n) last = last.next();
    Excerpt out;
    out.offset = first.position();
    for (QTextBlock block = first;; block = block.next()) {
        out.text += block.text();
        if (block == last) break;
        out.text += u'\n';
    }
    return out;
}

QString SqlEditor::textBetween(int from, int to) const {
    QTextCursor range(document());
    const int end = document()->characterCount() - 1;
    range.setPosition(qBound(0, from, end));
    range.setPosition(qBound(0, to, end), QTextCursor::KeepAnchor);
    return range.selectedText().replace(QChar::ParagraphSeparator, u'\n');
}

int SqlEditor::gutterWidth() const {
    const int digits = qMax(kMinDigits, int(QString::number(blockCount()).size()));
    return 2 * kGutterPad + fontMetrics().horizontalAdvance(QLatin1Char('9')) * digits + kFoldColumn;
}

namespace {
int indentOf(const QString& line, int tab) {
    int width = 0;
    for (const QChar c : line) {
        if (c == u' ') ++width;
        else if (c == u'\t') width += tab - width % tab;
        else break;
    }
    return width;
}
}  // namespace

// Statements first; a line with deeper lines under it where no statement starts.
QMap<int, int> SqlEditor::foldRegions() const {
    if (!regionsStale_) return regions_;
    regions_.clear();
    const QString text = toPlainText();
    for (const rowan::SqlStatement& statement : rowan::sqlscript::split(text)) {
        int end = statement.offset + int(statement.text.size());
        while (end > statement.offset && text.at(end - 1).isSpace()) --end;
        QTextBlock start = document()->findBlock(statement.offset);
        const int last = document()->findBlock(qMax(statement.offset, end - 1)).blockNumber();
        // From its first real line: comments and blank lines above it fold on their own.
        while (start.blockNumber() < last && (start.text().trimmed().isEmpty() || start.text().trimmed().startsWith(QLatin1String("--"))))
            start = start.next();
        if (last > start.blockNumber()) regions_.insert(start.blockNumber(), last);
    }
    const int tab = qMax(1, int(tabStopDistance() / qMax(1, fontMetrics().horizontalAdvance(QLatin1Char(' ')))));
    for (QTextBlock block = document()->firstBlock(); block.isValid(); block = block.next()) {
        const QString line = block.text();
        if (line.trimmed().isEmpty() || regions_.contains(block.blockNumber())) continue;
        const int indent = indentOf(line, tab);
        int last = -1;
        for (QTextBlock next = block.next(); next.isValid(); next = next.next()) {
            if (next.text().trimmed().isEmpty()) continue;
            if (indentOf(next.text(), tab) <= indent) break;
            last = next.blockNumber();
        }
        if (last > block.blockNumber()) regions_.insert(block.blockNumber(), last);
    }
    regionsStale_ = false;
    return regions_;
}

bool SqlEditor::isFolded(int blockNumber) const {
    for (const QTextCursor& fold : folds_)
        if (fold.block().blockNumber() == blockNumber) return true;
    return false;
}

void SqlEditor::toggleFold(int blockNumber) {
    for (int i = 0; i < folds_.size(); ++i)
        if (folds_[i].block().blockNumber() == blockNumber) {
            folds_.removeAt(i);
            applyFolds();
            return;
        }
    if (!foldRegions().contains(blockNumber)) return;
    folds_.append(QTextCursor(document()->findBlockByNumber(blockNumber)));
    applyFolds();
    // The caret leaves what's hidden for the folded line.
    if (!textCursor().block().isVisible()) {
        QTextCursor at(document()->findBlockByNumber(blockNumber));
        at.movePosition(QTextCursor::EndOfBlock);
        setTextCursor(at);
    }
}

void SqlEditor::foldAll() {
    folds_.clear();
    const QMap<int, int> regions = foldRegions();
    for (auto it = regions.cbegin(); it != regions.cend(); ++it)
        folds_.append(QTextCursor(document()->findBlockByNumber(it.key())));
    applyFolds();
    if (!textCursor().block().isVisible()) {
        QTextCursor at = textCursor();
        while (!at.block().isVisible() && at.block().previous().isValid()) at.movePosition(QTextCursor::PreviousBlock);
        at.movePosition(QTextCursor::EndOfBlock);
        setTextCursor(at);
    }
}

void SqlEditor::unfoldAll() {
    folds_.clear();
    applyFolds();
}

QList<int> SqlEditor::foldedLines() const {
    QList<int> lines;
    for (const QTextCursor& fold : folds_) lines.append(fold.block().blockNumber());
    std::sort(lines.begin(), lines.end());
    return lines;
}

// Lines that no longer start a fold (the file changed since) are passed over.
void SqlEditor::setFoldedLines(const QList<int>& lines) {
    folds_.clear();
    const QMap<int, int> regions = foldRegions();
    for (int line : lines)
        if (regions.contains(line)) folds_.append(QTextCursor(document()->findBlockByNumber(line)));
    applyFolds();
    if (!textCursor().block().isVisible()) {
        QTextCursor at = textCursor();
        while (!at.block().isVisible() && at.block().previous().isValid()) at.movePosition(QTextCursor::PreviousBlock);
        setTextCursor(at);
    }
}

// Shows every line, then hides what each fold still covers. A fold whose region
// went away with an edit goes too.
void SqlEditor::applyFolds() {
    applyingFolds_ = true;
    const QMap<int, int> regions = foldRegions();
    QList<QTextCursor> kept;
    QSet<int> hidden;
    for (const QTextCursor& fold : std::as_const(folds_)) {
        const int first = fold.block().blockNumber();
        if (!regions.contains(first) || isFoldedIn(kept, regions, first)) continue;
        kept.append(fold);
        for (int n = first + 1; n <= regions.value(first); ++n) hidden.insert(n);
    }
    const bool foldsMoved = folds_.size() != kept.size() || [&] {
        for (int i = 0; i < kept.size(); ++i)
            if (kept[i].block().blockNumber() != folds_[i].block().blockNumber()) return true;
        return false;
    }();
    folds_ = kept;
    bool changed = false;
    for (QTextBlock block = document()->firstBlock(); block.isValid(); block = block.next()) {
        const bool visible = !hidden.contains(block.blockNumber());
        if (block.isVisible() != visible) {
            block.setVisible(visible);
            changed = true;
        }
    }
    if (changed) {
        document()->markContentsDirty(0, document()->characterCount());
        viewport()->update();
    }
    gutter_->update();
    applyingFolds_ = false;
    if (changed || foldsMoved) emit foldsChanged();
}

// The caret in a hidden line (a search, Ctrl+End) opens the fold around it.
void SqlEditor::revealCursor() {
    if (folds_.isEmpty() || applyingFolds_ || textCursor().block().isVisible()) return;
    const int line = textCursor().blockNumber();
    const QMap<int, int> regions = foldRegions();
    folds_.removeIf([&](const QTextCursor& fold) {
        const int first = fold.block().blockNumber();
        return line > first && line <= regions.value(first, -1);
    });
    applyFolds();
}

void SqlEditor::gutterClicked(int y) {
    for (QTextBlock block = firstVisibleBlock(); block.isValid(); block = block.next()) {
        if (!block.isVisible()) continue;
        const QRectF box = blockBoundingGeometry(block).translated(contentOffset());
        if (box.top() > y) break;
        if (box.bottom() >= y) {
            toggleFold(block.blockNumber());
            return;
        }
    }
}

void SqlEditor::paintGutter(QPaintEvent* event, QWidget* gutter) {
    QPainter p(gutter);
    p.fillRect(event->rect(), uikit::color(Token::BgWindow));
    p.setFont(font());

    // A large script keeps the folds it had until typing pauses (see foldTimer_).
    const QMap<int, int> regions = isLarge() && regionsStale_ ? regions_ : foldRegions();
    QTextBlock block = firstVisibleBlock();
    int number = block.blockNumber() + 1;
    int top = qRound(blockBoundingGeometry(block).translated(contentOffset()).top());
    while (block.isValid() && top <= event->rect().bottom()) {
        const int height = qRound(blockBoundingRect(block).height());
        if (block.isVisible()) {
            if (number == errorLine_) {
                QColor row = uikit::color(Token::Danger);
                row.setAlphaF(kErrorRowAlpha);
                p.fillRect(0, top, gutter->width(), height, row);
                p.fillRect(0, top, kErrorBarWidth, height, uikit::color(Token::Danger));
            }
            // relativenumber's own line stands out, as Vim draws it.
            const bool current = vim_->isEnabled() && VimConfig::instance().options.relativeNumber &&
                                 number - 1 == textCursor().blockNumber();
            p.setPen(uikit::color(number == errorLine_ ? Token::DangerText : current ? Token::TextSecondary : Token::TextTertiary));
            p.drawText(0, top, gutter->width() - kGutterPad - kFoldColumn, height, Qt::AlignRight | Qt::AlignVCenter,
                       lineLabel(number - 1));
            // A fold's chevron: down when open, right when folded.
            if (regions.contains(number - 1)) {
                const bool folded = isFolded(number - 1);
                const QPointF c(gutter->width() - kGutterPad / 2.0 - kFoldColumn / 2.0, top + height / 2.0);
                QPen pen(uikit::color(folded ? Token::TextSecondary : Token::TextTertiary), 1.5);
                pen.setCapStyle(Qt::RoundCap);
                pen.setJoinStyle(Qt::RoundJoin);
                p.save();
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(pen);
                const qreal k = kChevron;
                if (folded)
                    p.drawPolyline(QPolygonF({c + QPointF(-k / 2, -k), c + QPointF(k / 2, 0), c + QPointF(-k / 2, k)}));
                else
                    p.drawPolyline(QPolygonF({c + QPointF(-k, -k / 2), c + QPointF(0, k / 2), c + QPointF(k, -k / 2)}));
                p.restore();
            }
        }
        block = block.next();
        top += height;
        ++number;
    }
}

QString SqlEditor::lineLabel(int blockNumber) const {
    if (!vim_->isEnabled()) return QString::number(blockNumber + 1);
    const VimConfig::Options& o = VimConfig::instance().options;
    const int current = textCursor().blockNumber();
    if (o.relativeNumber) {
        if (blockNumber != current) return QString::number(qAbs(blockNumber - current));
        return o.number ? QString::number(blockNumber + 1) : QStringLiteral("0");
    }
    return o.number ? QString::number(blockNumber + 1) : QString();
}

// The caret keeps scrolloff lines between it and the top and bottom edges.
void SqlEditor::keepScrollOff() {
    if (!vim_->isEnabled()) return;
    const int margin = VimConfig::instance().options.scrollOff;
    if (margin <= 0) return;
    const int visible = qMax(1, viewport()->height() / qMax(1, fontMetrics().lineSpacing()));
    const int keep = qMin(margin, (visible - 1) / 2);
    const int line = textCursor().blockNumber();
    QScrollBar* bar = verticalScrollBar();
    const int first = bar->value();  // lines, with no wrapping
    if (line - first < keep) bar->setValue(qMax(0, line - keep));
    else if (first + visible - 1 - line < keep) bar->setValue(line - visible + 1 + keep);
}

void SqlEditor::resizeEvent(QResizeEvent* event) {
    QPlainTextEdit::resizeEvent(event);
    const QRect area = contentsRect();
    gutter_->setGeometry(area.left(), area.top(), gutterWidth(), area.height());
}

void SqlEditor::changeEvent(QEvent* event) {
    QPlainTextEdit::changeEvent(event);
    if (event->type() == QEvent::PaletteChange) refreshMarker();
    // A read-only viewer (the inspector's statement, a DDL) is no place for Vim.
    if (event->type() == QEvent::ReadOnlyChange) {
        vim_->setEnabled(!isReadOnly() && EditorOptions::instance().vimMode());
        gutter_->update();
    }
}

void SqlEditor::markError(int offset) {
    const QTextBlock block = document()->findBlock(qBound(0, offset, document()->characterCount() - 1));
    errorLine_ = block.blockNumber() + 1;
    errorText_ = isLarge() ? QString() : toPlainText();
    errorRevision_ = document()->revision();
    refreshMarker();
}

void SqlEditor::clearError() {
    if (!errorLine_) return;
    errorLine_ = 0;
    refreshMarker();
}

void SqlEditor::refreshMarker() {
    QList<QTextEdit::ExtraSelection> selections;
    // The line being edited, faintly; read-only blocks have no such line.
    if (EditorOptions::instance().highlightCurrentLine() && !isReadOnly() && !textCursor().hasSelection()) {
        QTextEdit::ExtraSelection line;
        line.cursor = textCursor();
        line.cursor.clearSelection();
        line.format.setBackground(uikit::color(Token::HoverTint));
        line.format.setProperty(QTextFormat::FullWidthSelection, true);
        selections.append(line);
    }
    for (int i = 0; i < matches_.size(); ++i) {
        QTextEdit::ExtraSelection found;
        found.cursor = matches_[i];
        QColor tint = uikit::color(Token::Warning);
        tint.setAlphaF(i == currentMatch_ ? kCurrentMatchAlpha : kMatchAlpha);
        found.format.setBackground(tint);
        selections.append(found);
    }
    for (const QTextCursor& caret : std::as_const(carets_)) {
        if (!caret.hasSelection()) continue;
        QTextEdit::ExtraSelection selected;
        selected.cursor = caret;
        selected.format.setBackground(palette().color(QPalette::Highlight));
        selected.format.setForeground(palette().color(QPalette::HighlightedText));
        selections.append(selected);
    }
    if (errorLine_) {
        QTextEdit::ExtraSelection selection;
        const QTextBlock block = document()->findBlockByNumber(errorLine_ - 1);
        selection.cursor = QTextCursor(block);
        QColor row = uikit::color(Token::Danger);
        row.setAlphaF(kErrorRowAlpha);
        selection.format.setBackground(row);
        selection.format.setProperty(QTextFormat::FullWidthSelection, true);
        selections.append(selection);
    }
    setExtraSelections(selections);
    gutter_->update();
}

namespace {

// Run Current and Run All are keymap actions the editor answers itself, so the
// window's Ctrl+Enter (a new editor) never takes them. Function keys and keys with
// Ctrl or Alt only: nothing else can be a shortcut.
enum class RunKey { None, Current, All };
RunKey runKey(const QKeyEvent* event) {
    const bool function = event->key() >= Qt::Key_F1 && event->key() <= Qt::Key_F35;
    if (!function && !(event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) return RunKey::None;
    const QKeySequence pressed = ActionRegistry::normalized(QKeySequence(event->keyCombination()));
    const auto matches = [&](const char* id, const QKeySequence& standard) {
        for (const QKeySequence& key : ActionRegistry::currentKeys(QString::fromLatin1(id), {standard}))
            if (ActionRegistry::normalized(key) == pressed) return true;
        return false;
    };
    if (matches("conn.runAll", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Return))) return RunKey::All;
    if (matches("conn.runCurrent", QKeySequence(Qt::CTRL | Qt::Key_Return))) return RunKey::Current;
    return RunKey::None;
}

}  // namespace

// AltGr arrives as Ctrl+Alt. On layouts where it types a character ({ [ @ on a
// German keyboard), the character wins over any Ctrl+Alt shortcut. Elsewhere
// Ctrl+Alt is a shortcut, and one with no action types nothing.
bool SqlEditor::event(QEvent* event) {
    if (event->type() == QEvent::ShortcutOverride) {
        auto* key = static_cast<QKeyEvent*>(event);
        if (vim_->wantsKey(key)) {
            event->accept();
            return true;
        }
        // Run Current and Run All (Ctrl+Enter, Ctrl+Shift+Enter unless rebound) run here,
        // before any window shortcut on the same keys can take them.
        if (runKey(key) != RunKey::None) {
            event->accept();
            return true;
        }
        if (!isReadOnly() && ActionRegistry::typesAltGrCharacter(key)) {
            event->accept();
            return true;
        }
        // Esc with several carets is the editor's: back to one.
        if (key->key() == Qt::Key_Escape && !carets_.isEmpty()) {
            event->accept();
            return true;
        }
    }
    return QPlainTextEdit::event(event);
}

void SqlEditor::keyPressEvent(QKeyEvent* event) {
    if (const RunKey run = runKey(event); run != RunKey::None) {
        if (run == RunKey::All) emit runAllRequested();
        else emit runRequested();
        return;
    }
    if (event->key() == Qt::Key_F5) {
        emit runAllRequested();
        return;
    }
    const Qt::KeyboardModifiers chord = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier);
    if (chord == (Qt::ControlModifier | Qt::AltModifier) && !event->text().isEmpty() &&
        !ActionRegistry::typesAltGrCharacter(event)) {
        event->ignore();
        return;
    }
    if (vim_->isEnabled() && vim_->handleKey(event)) return;
    typeKey(event);
}

void SqlEditor::typeKey(QKeyEvent* event) {
    if (carets_.isEmpty()) {
        singleKey(event);
        return;
    }
    // Several carets.
    if (event->key() == Qt::Key_Escape) {
        clearExtraCarets();
        return;
    }
    if (event->matches(QKeySequence::Undo) || event->matches(QKeySequence::Redo) || event->matches(QKeySequence::SelectAll)) {
        clearExtraCarets();
        QPlainTextEdit::keyPressEvent(event);
        return;
    }
    if (event->matches(QKeySequence::Copy) || event->matches(QKeySequence::Cut)) {
        QStringList parts;
        for (const QTextCursor& caret : allCarets())
            parts.append(caret.selectedText().replace(QChar::ParagraphSeparator, u'\n'));
        QGuiApplication::clipboard()->setText(parts.join(u'\n'));
        if (event->matches(QKeySequence::Cut) && !isReadOnly()) playAtCarets([this] { textCursor().removeSelectedText(); });
        return;
    }
    if (event->matches(QKeySequence::Paste)) {
        if (!isReadOnly()) pasteAtCarets();
        return;
    }
    playAtCarets([this, event] { singleKey(event); });
}

// One line of the clipboard per caret when the counts match; otherwise all of it at each.
void SqlEditor::pasteAtCarets() {
    const QString text = QGuiApplication::clipboard()->text();
    const QStringList lines = text.split(u'\n');
    const bool spread = lines.size() == caretCount();
    int next = 0;
    QHash<int, QString> byPosition;  // each caret's piece, by where it starts
    for (const QTextCursor& caret : allCarets()) byPosition.insert(caret.selectionStart(), spread ? lines[next++] : text);
    playAtCarets([this, &byPosition] {
        QTextCursor cursor = textCursor();
        cursor.insertText(byPosition.value(cursor.selectionStart()));
        setTextCursor(cursor);
    });
}

// Each caret takes a turn as the text cursor, the main one last, all in one undo step.
void SqlEditor::playAtCarets(const std::function<void()>& step) {
    QList<QTextCursor> extras = carets_;
    QTextCursor main = textCursor();
    QTextCursor group = main;
    group.beginEditBlock();
    for (QTextCursor& caret : extras) {
        replayingExtra_ = true;
        setTextCursor(caret);
        step();
        caret = textCursor();
    }
    replayingExtra_ = false;
    setTextCursor(main);
    step();
    group.endEditBlock();
    carets_ = extras;
    normalizeCarets();
}

void SqlEditor::singleKey(QKeyEvent* event) {
    const bool enter = event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter;
    const EditorOptions& options = EditorOptions::instance();
    if (event->key() == Qt::Key_Backtab) {
        indentSelection(true);
        return;
    }
    if (event->key() == Qt::Key_Tab && !(event->modifiers() & Qt::ControlModifier)) {
        QTextCursor cursor = textCursor();
        if (cursor.hasSelection() &&
            document()->findBlock(cursor.selectionStart()) != document()->findBlock(cursor.selectionEnd())) {
            indentSelection(false);
        } else if (options.insertSpaces()) {
            // Up to the next tab stop, so columns line up.
            const int column = cursor.positionInBlock();
            cursor.insertText(QString(options.tabSize() - column % options.tabSize(), QLatin1Char(' ')));
        } else {
            cursor.insertText(QStringLiteral("\t"));
        }
        return;
    }
    if (options.autoClose() && autoCloseKey(event)) return;
    if (enter) {
        // Keep the current line's indent.
        const QString line = textCursor().block().text();
        int indent = 0;
        while (indent < line.size() && line[indent].isSpace()) ++indent;
        QPlainTextEdit::keyPressEvent(event);
        textCursor().insertText(line.left(indent));
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

QList<QTextCursor> SqlEditor::allCarets() const {
    QList<QTextCursor> all = carets_;
    all.append(textCursor());
    std::sort(all.begin(), all.end(), [](const QTextCursor& a, const QTextCursor& b) { return a.selectionStart() < b.selectionStart(); });
    return all;
}

// Carets that meet become one; the main caret is never dropped.
void SqlEditor::normalizeCarets() {
    const QTextCursor main = textCursor();
    QList<QTextCursor> kept;
    for (const QTextCursor& caret : std::as_const(carets_)) {
        const auto overlaps = [&caret](const QTextCursor& other) {
            if (caret.position() == other.position() && caret.anchor() == other.anchor()) return true;
            if (!caret.hasSelection() || !other.hasSelection())
                return caret.position() == other.position();
            return caret.selectionStart() < other.selectionEnd() && other.selectionStart() < caret.selectionEnd();
        };
        if (overlaps(main)) continue;
        bool seen = false;
        for (const QTextCursor& k : std::as_const(kept)) seen |= overlaps(k);
        if (!seen) kept.append(caret);
    }
    carets_ = kept;
    refreshMarker();
    viewport()->update();
}

void SqlEditor::setExtraCarets(const QList<QTextCursor>& carets) {
    carets_ = carets;
    normalizeCarets();
}

void SqlEditor::clearExtraCarets() {
    if (carets_.isEmpty()) return;
    carets_.clear();
    refreshMarker();
    viewport()->update();
}

void SqlEditor::addCaretAbove() {
    QList<QTextCursor> all = allCarets();
    QTextCursor top = all.first();
    top.clearSelection();
    const int column = textCursor().positionInBlock();
    if (!top.block().previous().isValid()) return;
    QTextCursor above(top.block().previous());
    above.setPosition(above.block().position() + qMin(column, above.block().length() - 1));
    carets_.append(above);
    normalizeCarets();
}

void SqlEditor::addCaretBelow() {
    QList<QTextCursor> all = allCarets();
    QTextCursor bottom = all.last();
    bottom.clearSelection();
    const int column = textCursor().positionInBlock();
    if (!bottom.block().next().isValid()) return;
    QTextCursor below(bottom.block().next());
    below.setPosition(below.block().position() + qMin(column, below.block().length() - 1));
    carets_.append(below);
    normalizeCarets();
}

// The word under the caret first; then each press adds the next match after the last one.
void SqlEditor::selectNextOccurrence() {
    QTextCursor main = textCursor();
    if (!main.hasSelection()) {
        main.select(QTextCursor::WordUnderCursor);
        if (main.hasSelection()) setTextCursor(main);
        refreshMarker();
        return;
    }
    const QString needle = main.selectedText();
    int from = 0;
    for (const QTextCursor& caret : allCarets()) from = qMax(from, caret.selectionEnd());
    QTextCursor found = document()->find(needle, from, QTextDocument::FindCaseSensitively);
    if (found.isNull()) found = document()->find(needle, 0, QTextDocument::FindCaseSensitively);
    if (found.isNull()) return;
    for (const QTextCursor& caret : allCarets())
        if (caret.selectionStart() == found.selectionStart()) return;  // every one is picked already
    carets_.append(main);
    setTextCursor(found);
    normalizeCarets();
}

void SqlEditor::selectAllOccurrences() {
    QTextCursor main = textCursor();
    if (!main.hasSelection()) {
        main.select(QTextCursor::WordUnderCursor);
        if (!main.hasSelection()) return;
        setTextCursor(main);
    }
    const QString needle = main.selectedText();
    QList<QTextCursor> found;
    for (QTextCursor at = document()->find(needle, 0, QTextDocument::FindCaseSensitively); !at.isNull();
         at = document()->find(needle, at.selectionEnd(), QTextDocument::FindCaseSensitively))
        if (at.selectionStart() != main.selectionStart()) found.append(at);
    carets_ = found;
    normalizeCarets();
}

// -- at the start of each line every caret touches, or off again when all have it.
void SqlEditor::toggleLineComment() {
    if (isReadOnly()) return;
    QList<int> lines;
    for (const QTextCursor& caret : allCarets()) {
        const int first = document()->findBlock(caret.selectionStart()).blockNumber();
        int last = document()->findBlock(caret.selectionEnd()).blockNumber();
        // A selection ending at a line's start doesn't take that line.
        if (caret.hasSelection() && last > first && document()->findBlock(caret.selectionEnd()).position() == caret.selectionEnd()) --last;
        for (int line = first; line <= last; ++line)
            if (!lines.contains(line)) lines.append(line);
    }
    std::sort(lines.begin(), lines.end());
    bool all = true;
    int indent = INT_MAX;
    for (int line : lines) {
        const QString text = document()->findBlockByNumber(line).text();
        if (text.trimmed().isEmpty()) continue;
        int lead = 0;
        while (lead < text.size() && text[lead].isSpace()) ++lead;
        indent = qMin(indent, lead);
        all &= text.mid(lead).startsWith(QLatin1String("--"));
    }
    if (indent == INT_MAX) indent = 0;
    QTextCursor edit = textCursor();
    edit.beginEditBlock();
    for (int line : lines) {
        const QTextBlock block = document()->findBlockByNumber(line);
        const QString text = block.text();
        if (text.trimmed().isEmpty()) continue;
        QTextCursor at(block);
        if (all) {
            int lead = 0;
            while (lead < text.size() && text[lead].isSpace()) ++lead;
            const int width = text.mid(lead).startsWith(QLatin1String("-- ")) ? 3 : 2;
            at.setPosition(block.position() + lead);
            at.setPosition(block.position() + lead + width, QTextCursor::KeepAnchor);
            at.removeSelectedText();
        } else {
            at.setPosition(block.position() + indent);
            at.insertText(QStringLiteral("-- "));
        }
    }
    edit.endEditBlock();
    refreshMarker();
}

// /* … */ around each caret's selection, or off when it's already wrapped. With
// nothing selected, an empty pair with the caret inside.
void SqlEditor::toggleBlockComment() {
    if (isReadOnly()) return;
    playAtCarets([this] {
        QTextCursor cursor = textCursor();
        const QString text = cursor.selectedText();
        if (!cursor.hasSelection()) {
            cursor.insertText(QStringLiteral("/*  */"));
            cursor.movePosition(QTextCursor::Left, QTextCursor::MoveAnchor, 3);
        } else if (text.startsWith(QLatin1String("/*")) && text.endsWith(QLatin1String("*/")) && text.size() >= 4) {
            QString inner = text.mid(2, text.size() - 4);
            if (inner.startsWith(u' ') && inner.endsWith(u' ') && inner.size() >= 2) inner = inner.mid(1, inner.size() - 2);
            const int start = cursor.selectionStart();
            cursor.insertText(inner.replace(QChar::ParagraphSeparator, u'\n'));
            cursor.setPosition(start, QTextCursor::KeepAnchor);
        } else {
            const int start = cursor.selectionStart();
            const QString wrapped = QStringLiteral("/* ") + QString(text).replace(QChar::ParagraphSeparator, u'\n') + QStringLiteral(" */");
            cursor.insertText(wrapped);
            cursor.setPosition(start, QTextCursor::KeepAnchor);
        }
        setTextCursor(cursor);
    });
}

void SqlEditor::zoomIn() { EditorOptions::instance().setEditorZoom(EditorOptions::instance().editorZoom() + 1); }
void SqlEditor::zoomOut() { EditorOptions::instance().setEditorZoom(EditorOptions::instance().editorZoom() - 1); }

void SqlEditor::transformCase(Case to) {
    if (isReadOnly()) return;
    playAtCarets([this, to] {
        QTextCursor cursor = textCursor();
        if (!cursor.hasSelection()) cursor.select(QTextCursor::WordUnderCursor);
        if (!cursor.hasSelection()) return;
        const bool forward = cursor.position() >= cursor.anchor();
        const int start = cursor.selectionStart();
        QString text = cursor.selectedText();
        if (to == Case::Upper) {
            text = text.toUpper();
        } else if (to == Case::Lower) {
            text = text.toLower();
        } else {
            bool wordStart = true;
            for (QChar& c : text) {
                c = wordStart ? c.toUpper() : c.toLower();
                wordStart = !c.isLetterOrNumber() && c != u'_' && c != u'\'';
            }
        }
        cursor.insertText(text);
        const int end = cursor.position();
        cursor.setPosition(forward ? start : end);
        cursor.setPosition(forward ? end : start, QTextCursor::KeepAnchor);
        setTextCursor(cursor);
    });
}

void SqlEditor::setSearchMatches(const QList<QTextCursor>& matches, int current) {
    matches_ = matches;
    currentMatch_ = current;
    refreshMarker();
}

// The other carets, drawn like the main one.
void SqlEditor::paintEvent(QPaintEvent* event) {
    QPlainTextEdit::paintEvent(event);
    if (const int head = vim_->visualCaret(); head >= 0 && hasFocus()) {  // Vim's caret in Visual, a block
        QTextCursor at(document());
        at.setPosition(qBound(0, head, document()->characterCount() - 1));
        QRect r = cursorRect(at);
        r.setWidth(qMax(1, fontMetrics().horizontalAdvance(u'M')));
        QPainter p(viewport());
        p.setCompositionMode(QPainter::RasterOp_NotDestination);
        p.fillRect(r, Qt::white);
    }
    // A folded line ends with ⋯, which opens it again.
    if (!folds_.isEmpty()) {
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        for (const QTextCursor& fold : std::as_const(folds_)) {
            const QRect pill = foldPill(fold.block());
            if (!pill.intersects(event->rect())) continue;
            QColor fill = uikit::color(Token::TextTertiary);
            fill.setAlphaF(fill.alphaF() * kFoldPillAlpha);
            p.setPen(Qt::NoPen);
            p.setBrush(fill);
            p.drawRoundedRect(pill, metric::radiusSmall, metric::radiusSmall);
            p.setPen(uikit::color(Token::TextSecondary));
            p.drawText(pill, Qt::AlignCenter, QStringLiteral("\u22EF"));
        }
    }
    if (carets_.isEmpty()) return;
    QPainter p(viewport());
    const QColor color = palette().color(QPalette::Text);
    for (const QTextCursor& caret : std::as_const(carets_)) {
        QRect r = cursorRect(caret);
        r.setWidth(qMax(1, cursorWidth()));
        p.fillRect(r, color);
    }
}

QRect SqlEditor::foldPill(const QTextBlock& block) const {
    if (!block.isValid() || !block.isVisible()) return {};
    QTextCursor end(block);
    end.movePosition(QTextCursor::EndOfBlock);
    const QRect at = cursorRect(end);
    const int width = fontMetrics().horizontalAdvance(QStringLiteral("\u22EF")) + 2 * metric::s4;
    return QRect(at.right() + metric::s4, at.top() + 1, width, at.height() - 2);
}

// Ctrl+click adds a caret (or takes one away); Alt+drag selects a rectangle, a caret a line.
void SqlEditor::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton && event->modifiers() == Qt::NoModifier)
        for (const QTextCursor& fold : std::as_const(folds_))
            if (foldPill(fold.block()).contains(event->position().toPoint())) {
                toggleFold(fold.block().blockNumber());
                return;
            }
    if (event->button() == Qt::LeftButton) {
        const Qt::KeyboardModifiers mods = event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
        if (mods == Qt::ControlModifier) {
            const QTextCursor at = cursorForPosition(event->position().toPoint());
            for (int i = 0; i < carets_.size(); ++i)
                if (carets_[i].position() == at.position() && !carets_[i].hasSelection()) {
                    carets_.removeAt(i);
                    normalizeCarets();
                    return;
                }
            if (at.position() != textCursor().position()) {
                carets_.append(textCursor());
                setTextCursor(at);
                normalizeCarets();
            }
            setFocus();
            return;
        }
        if (mods == Qt::AltModifier) {
            rectSelecting_ = true;
            rectAnchor_ = event->position().toPoint();
            carets_.clear();
            setTextCursor(cursorForPosition(rectAnchor_));
            setFocus();
            refreshMarker();
            return;
        }
        clearExtraCarets();
    }
    QPlainTextEdit::mousePressEvent(event);
    if (event->button() == Qt::LeftButton) vim_->leaveVisual();
}

void SqlEditor::mouseMoveEvent(QMouseEvent* event) {
    if (!rectSelecting_) {
        QPlainTextEdit::mouseMoveEvent(event);
        return;
    }
    const QPoint now = event->position().toPoint();
    const int firstLine = cursorForPosition(QPoint(rectAnchor_.x(), rectAnchor_.y())).blockNumber();
    const int lastLine = cursorForPosition(now).blockNumber();
    const int step = lastLine >= firstLine ? 1 : -1;
    QList<QTextCursor> lines;
    for (int line = firstLine;; line += step) {
        const QTextBlock block = document()->findBlockByNumber(line);
        const int y = qRound(blockBoundingGeometry(block).translated(contentOffset()).center().y());
        const QTextCursor from = cursorForPosition(QPoint(rectAnchor_.x(), y));
        const QTextCursor to = cursorForPosition(QPoint(now.x(), y));
        QTextCursor caret(document());
        caret.setPosition(from.position());
        caret.setPosition(to.position(), QTextCursor::KeepAnchor);
        lines.append(caret);
        if (line == lastLine) break;
    }
    setTextCursor(lines.takeLast());  // the line under the mouse is the main one
    carets_ = lines;
    normalizeCarets();
}

void SqlEditor::mouseReleaseEvent(QMouseEvent* event) {
    if (rectSelecting_) {
        rectSelecting_ = false;
        return;
    }
    QPlainTextEdit::mouseReleaseEvent(event);
    if (textCursor().hasSelection()) vim_->beginVisualFrom(textCursor().anchor(), textCursor().position());
}

void SqlEditor::mouseDoubleClickEvent(QMouseEvent* event) {
    QPlainTextEdit::mouseDoubleClickEvent(event);  // a word, picked: Visual in Vim
    if (textCursor().hasSelection()) vim_->beginVisualFrom(textCursor().anchor(), textCursor().position());
}

void SqlEditor::contextMenuEvent(QContextMenuEvent* event) {
    QMenu* menu = createStandardContextMenu(event->pos());
    menu->addSeparator();
    const QString selected = textCursor().selectedText();
    QAction* find = menu->addAction(tr("Use Selection for Find"), this, [this, selected] { emit findRequested(selected); });
    find->setEnabled(!selected.isEmpty() && !selected.contains(QChar::ParagraphSeparator));
    QMenu* transform = menu->addMenu(tr("Transform"));
    transform->setEnabled(!isReadOnly());
    transform->addAction(tr("Make Upper Case"), this, [this] { transformCase(Case::Upper); });
    transform->addAction(tr("Make Lower Case"), this, [this] { transformCase(Case::Lower); });
    transform->addAction(tr("Capitalize"), this, [this] { transformCase(Case::Capitalize); });
    QAction* comment = menu->addAction(tr("Toggle Line Comment"), this, &SqlEditor::toggleLineComment);
    comment->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Slash));
    comment->setEnabled(!isReadOnly());
    QAction* block = menu->addAction(tr("Toggle Block Comment"), this, &SqlEditor::toggleBlockComment);
    block->setShortcut(QKeySequence(Qt::CTRL | Qt::ALT | Qt::Key_Slash));
    block->setEnabled(!isReadOnly());
    QMenu* folding = menu->addMenu(tr("Code Folding"));
    folding->setObjectName(QStringLiteral("CodeFoldingMenu"));
    folding->addAction(tr("Fold All"), this, &SqlEditor::foldAll)->setEnabled(!foldRegions().isEmpty());
    folding->addAction(tr("Unfold All"), this, &SqlEditor::unfoldAll)->setEnabled(!folds_.isEmpty());
    if (menuExtender_) {
        menu->addSeparator();
        menuExtender_(menu);
    }
    menu->exec(event->globalPos());
    delete menu;
}

void SqlEditor::formatSql() {
    reformat([](const QString& body) { return rowan::sqlformat::format(body, EditorOptions::instance().formatOptions()); });
}

void SqlEditor::uglifySql() {
    reformat([](const QString& body) { return rowan::sqlformat::uglify(body); });
}

void SqlEditor::reformat(const std::function<QString(const QString&)>& change) {
    if (isReadOnly()) return;
    QTextCursor cursor = textCursor();
    int start = cursor.selectionStart();
    int end = cursor.selectionEnd();
    if (!cursor.hasSelection()) {
        const QString script = toPlainText();
        const QList<rowan::SqlStatement> statements = rowan::sqlscript::split(script);
        const int index = rowan::sqlscript::indexAt(script, statements, cursor.position());
        if (index < 0) return;
        start = statements[index].offset;
        end = start + int(statements[index].text.size());
    }
    // The statement's first line's indent is the statement's own (Tabular Right's
    // padding before SELECT), so it's taken in and laid out again.
    const QTextBlock first = document()->findBlock(start);
    if (document()->toPlainText().mid(first.position(), start - first.position()).trimmed().isEmpty()) start = first.position();
    QTextCursor range(document());
    range.setPosition(start);
    range.setPosition(end, QTextCursor::KeepAnchor);
    const QString text = range.selectedText().replace(QChar::ParagraphSeparator, u'\n');
    // Blank lines around the statement belong to the script and stay put.
    int lead = 0;
    while (lead < text.size() && text[lead].isSpace()) ++lead;
    lead = int(text.left(lead).lastIndexOf(u'\n')) + 1;
    int trail = 0;
    while (trail < text.size() - lead && text[text.size() - 1 - trail].isSpace()) ++trail;
    const QString body = text.mid(lead, text.size() - lead - trail);
    if (body.isEmpty()) return;
    const QString formatted = change(body);
    if (formatted == body) return;
    range.setPosition(start + lead);
    range.setPosition(end - trail, QTextCursor::KeepAnchor);
    range.insertText(formatted);  // one undo step
    QTextCursor after(document());
    after.setPosition(start + lead);
    after.setPosition(start + lead + int(formatted.size()), QTextCursor::KeepAnchor);
    setTextCursor(after);
}

// Pairs brackets and quotes as they're typed. Returns true when it handled the key.
bool SqlEditor::autoCloseKey(QKeyEvent* event) {
    if (isReadOnly() || (event->modifiers() & (Qt::ControlModifier | Qt::AltModifier))) return false;
    QTextCursor cursor = textCursor();
    const QString line = cursor.block().text();
    const int at = cursor.positionInBlock();
    const QChar next = at < line.size() ? line[at] : QChar();
    const QChar before = at > 0 ? line[at - 1] : QChar();

    // Backspace between an empty pair takes both.
    if (event->key() == Qt::Key_Backspace && !cursor.hasSelection() && !before.isNull() &&
        closerFor(before) == next && !next.isNull()) {
        cursor.beginEditBlock();
        cursor.deleteChar();
        cursor.deletePreviousChar();
        cursor.endEditBlock();
        return true;
    }
    const QString text = event->text();
    if (text.size() != 1) return false;
    const QChar typed = text[0];

    // Typing a closer that's already there steps past it.
    if (!cursor.hasSelection() && typed == next && (typed == u')' || typed == u']' || typed == u'\'' || typed == u'"')) {
        cursor.movePosition(QTextCursor::NextCharacter);
        setTextCursor(cursor);
        return true;
    }
    const QChar closer = closerFor(typed);
    if (closer.isNull()) return false;
    if (cursor.hasSelection()) {  // wrap what's selected
        const QString inner = cursor.selectedText();
        cursor.insertText(typed + inner + closer);
        return true;
    }
    const bool quote = typed == u'\'' || typed == u'"';
    // A quote after a letter is an apostrophe or a closing quote; and only pair
    // before space, the end of the line or a closer.
    if (quote && (before.isLetterOrNumber() || before == typed)) return false;
    if (!next.isNull() && !next.isSpace() && next != u')' && next != u']' && next != u',' && next != u';') return false;
    cursor.insertText(QString(typed) + closer);
    cursor.movePosition(QTextCursor::PreviousCharacter);
    setTextCursor(cursor);
    return true;
}

// Tab and Shift+Tab move every selected line by one indent.
void SqlEditor::indentSelection(bool outdent) {
    const EditorOptions& options = EditorOptions::instance();
    const QString unit = options.insertSpaces() ? QString(options.tabSize(), QLatin1Char(' ')) : QStringLiteral("\t");
    QTextCursor cursor = textCursor();
    QTextBlock block = document()->findBlock(cursor.selectionStart());
    const QTextBlock last = document()->findBlock(cursor.hasSelection() ? cursor.selectionEnd() : cursor.position());
    cursor.beginEditBlock();
    while (block.isValid()) {
        QTextCursor edit(block);
        if (!outdent) {
            edit.insertText(unit);
        } else {
            const QString line = block.text();
            int remove = 0;
            if (line.startsWith(u'\t')) remove = 1;
            else
                while (remove < options.tabSize() && remove < line.size() && line[remove] == u' ') ++remove;
            edit.movePosition(QTextCursor::NextCharacter, QTextCursor::KeepAnchor, remove);
            edit.removeSelectedText();
        }
        if (block == last) break;
        block = block.next();
    }
    cursor.endEditBlock();
}

SqlHighlight::SqlHighlight(QTextDocument* document) : QObject(document), document_(document) {
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &SqlHighlight::applyTheme);
}

void SqlHighlight::setEnabled(bool on) {
    if (on == enabled_) return;
    enabled_ = on;
    if (on) {
        highlighter_ = new KSyntaxHighlighting::SyntaxHighlighter(document_);
        highlighter_->setDefinition(repository().definitionForName(kDefinition));
        applyTheme();
    } else {
        delete highlighter_;  // its formats go with it
        highlighter_ = nullptr;
    }
}

void SqlHighlight::applyTheme() {
    if (!highlighter_) return;
    highlighter_->setTheme(repository().theme(uikit::Theme::instance().isDark() ? QStringLiteral("Rowan Dark")
                                                                                 : QStringLiteral("Rowan Light")));
    highlighter_->rehighlight();
}
