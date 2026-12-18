#include "CodePreview.h"

#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPushButton>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTextBlock>
#include <QTextEdit>
#include <QtMath>

#include <memory>
#include <QVBoxLayout>

#include "QuerySheets.h"
#include "SqlEditor.h"
#include "uikit/EmptyState.h"
#include "uikit/FramelessWindow.h"
#include "uikit/Motion.h"
#include "uikit/SlidePanel.h"
#include "uikit/StatusBar.h"
#include "uikit/Style.h"
#include "uikit/Theme.h"

using rowan::ParamStatement;
using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kCardWidth = 620;
constexpr int kCardMinHeight = 200;
constexpr qreal kCardMaxShare = 0.6;  // of the window's height
constexpr int kHangingIndent = 4;    // characters a wrapped line steps in
const QSize kWindowSize(760, 560);
constexpr int kFailedTintAlpha = 48;  // the failed statement's lines, tinted, not covered

QString literal(const QString& value) {
    if (value.isNull()) return QStringLiteral("NULL");
    QString out = value;
    out.replace(QLatin1Char('\''), QStringLiteral("''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

// A statement as it's sent: its SQL, and the values bound to it in a comment.
QString statementText(const ParamStatement& st) {
    QString text = st.sql + QLatin1Char(';');
    QStringList params;
    for (int i = 0; i < st.params.size(); ++i) params.append(QStringLiteral("$%1 = %2").arg(i + 1).arg(literal(st.params[i])));
    if (!params.isEmpty()) text += QStringLiteral("  -- ") + params.join(QStringLiteral(", "));
    return text;
}

}  // namespace

CodePreviewContent::CodePreviewContent(bool inWindow, QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("CodePreview"));
    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::popoverPadding, metric::popoverPadding, metric::popoverPadding, metric::popoverPadding);
    layout->setSpacing(metric::s8);

    title_ = new QLabel(this);
    title_->setFont(uikit::font(FontRole::Title));

    // A rich-text view, since only its layout honours a hanging indent.
    view_ = new QTextEdit(this);
    view_->setObjectName(QStringLiteral("CodePreviewSql"));
    view_->setReadOnly(true);
    view_->setAcceptRichText(false);
    view_->setUndoRedoEnabled(false);
    view_->setFont(uikit::font(FontRole::Code));
    view_->document()->setDefaultFont(uikit::font(FontRole::Code));
    view_->setFrameShape(QFrame::NoFrame);
    view_->setLineWrapMode(QTextEdit::WidgetWidth);
    view_->document()->setDocumentMargin(metric::s8);  // the SQL clear of the box's edge, as in the editor
    view_->setAccessibleName(tr("Pending SQL"));
    (new SqlHighlight(view_->document()))->setEnabled(true);
    empty_ = new uikit::EmptyState(QStringLiteral("circle-check"), tr("No pending changes. Edits in the grid show here."), this);
    pages_ = new QStackedWidget(this);
    pages_->addWidget(view_);
    pages_->addWidget(empty_);

    error_ = new QLabel(this);
    error_->setObjectName(QStringLiteral("CodePreviewError"));
    error_->setProperty("role", "danger");
    error_->setWordWrap(true);
    error_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    error_->hide();

    showRow_ = new QPushButton(tr("Show Row"), this);
    showRow_->setToolTip(tr("Go to the row that stopped the commit"));
    showRow_->hide();
    discard_ = new QPushButton(tr("Discard"), this);
    discard_->setToolTip(tr("Discard Changes (Ctrl+Shift+Delete)"));
    markDestructive(discard_);
    commit_ = new QPushButton(tr("Commit"), this);
    commit_->setProperty("primary", true);
    commit_->setToolTip(tr("Commit (Ctrl+S)"));
    auto* buttons = new uikit::ButtonRow;
    buttons->setSpacing(metric::buttonSpacing);
    buttons->addWidget(showRow_);
    buttons->addStretch();
    buttons->addWidget(discard_);
    if (!inWindow) {
        auto* window = new QPushButton(tr("Open in Window"), this);
        window->setObjectName(QStringLiteral("CodePreviewOpenWindow"));
        window->setToolTip(tr("Keep the preview open while you edit"));
        buttons->addWidget(window);
        connect(window, &QPushButton::clicked, this, &CodePreviewContent::windowRequested);
    }
    buttons->addWidget(commit_);

    layout->addWidget(title_);
    layout->addWidget(pages_, 1);
    layout->addWidget(error_);
    layout->addLayout(buttons);

    connect(commit_, &QPushButton::clicked, this, &CodePreviewContent::commitRequested);
    connect(discard_, &QPushButton::clicked, this, &CodePreviewContent::discardRequested);
    connect(showRow_, &QPushButton::clicked, this, &CodePreviewContent::showRowRequested);
}

// BEGIN, the structure, then each table's rows, COMMIT, and what has to run after:
// the same statements, in the same order, that the commit sends.
void CodePreviewContent::setChanges(const QList<rowan::TableChanges>& changes, const rowan::CommitPlan& plan) {
    failed_ = -1;
    failure_.clear();
    error_->hide();
    showRow_->hide();
    lines_.clear();
    int rows = 0;
    for (const rowan::TableChanges& table : changes)
        rows += int(table.deletes.size() + table.updates.size() + table.inserts.size());
    count_ = int(plan.titles.size() + plan.after.size()) + rows;
    setBusy(false);
    discard_->setEnabled(count_ > 0);
    if (count_ == 0) {
        title_->setText(tr("Pending Changes"));
        view_->clear();
        pages_->setCurrentWidget(empty_);
        commit_->setEnabled(false);
        emit contentChanged();
        return;
    }
    title_->setText(count_ == 1 ? tr("1 Pending Change") : tr("%1 Pending Changes").arg(count_));

    QStringList out;
    int line = 0;
    const auto add = [&](const QString& text, bool statement) {
        const int lines = int(text.count(QLatin1Char('\n'))) + 1;
        if (statement) lines_.append({line, line + lines - 1});
        out.append(text);
        line += lines;
    };
    add(QStringLiteral("BEGIN;"), false);
    int at = 0;
    if (plan.schemaCount > 0) {
        add({}, false);
        add(tr("-- Structure"), false);
        for (const QString& title : plan.titles) add(QStringLiteral("--   ") + title, false);
        for (; at < plan.schemaCount && at < plan.statements.size(); ++at) add(statementText(plan.statements[at]), true);
    }
    for (const rowan::TableChanges& table : changes) {
        QStringList counts;
        if (!table.deletes.isEmpty()) counts.append(tr("%n deleted", nullptr, int(table.deletes.size())));
        if (!table.updates.isEmpty()) counts.append(tr("%n updated", nullptr, int(table.updates.size())));
        if (!table.inserts.isEmpty()) counts.append(tr("%n inserted", nullptr, int(table.inserts.size())));
        add({}, false);
        add(QStringLiteral("-- %1.%2: %3").arg(table.table.schema, table.table.name, counts.join(QStringLiteral(", "))), false);
        const int statements = int(table.deletes.size() + table.updates.size() + table.inserts.size());
        for (int i = 0; i < statements && at < plan.statements.size(); ++i, ++at) add(statementText(plan.statements[at]), true);
    }
    for (; at < plan.statements.size(); ++at) add(statementText(plan.statements[at]), true);
    add({}, false);
    add(QStringLiteral("COMMIT;"), false);
    // What Postgres won't run in a transaction goes once the rest is saved.
    if (!plan.after.isEmpty()) {
        add({}, false);
        add(tr("-- After the commit: these can't run inside a transaction."), false);
        for (const rowan::DdlStep& step : plan.after) add(QStringLiteral("--   ") + step.title + QLatin1Char('\n') + step.sql + QLatin1Char(';'), false);
    }
    const int scroll = view_->verticalScrollBar() ? view_->verticalScrollBar()->value() : 0;
    view_->setPlainText(out.join(QLatin1Char('\n')));
    // Wrapped lines hang under the first, so each statement still starts at the edge.
    QTextBlockFormat hang;
    const qreal indent = kHangingIndent * QFontMetricsF(view_->document()->defaultFont()).horizontalAdvance(QLatin1Char(' '));
    hang.setLeftMargin(indent);
    hang.setTextIndent(-indent);
    QTextCursor all(view_->document());
    all.select(QTextCursor::Document);
    all.mergeBlockFormat(hang);
    view_->setExtraSelections({});
    view_->verticalScrollBar()->setValue(scroll);  // a live window keeps its place as edits come in
    pages_->setCurrentWidget(view_);
    emit contentChanged();
}

int CodePreviewContent::contentHeight() const {
    if (QLayout* l = layout()) l->activate();
    const int chrome = height() - pages_->height();
    if (pages_->currentWidget() != view_) return chrome + empty_->sizeHint().height();
    // The document laid out at the view's width; a copy, so the view isn't disturbed.
    const QTextDocument* doc = view_->document();
    const int frame = view_->height() - view_->viewport()->height();
    const int lineHeight = QFontMetrics(doc->defaultFont()).lineSpacing();
    if (doc->blockCount() * lineHeight > window()->height()) return window()->height();  // it scrolls anyway
    std::unique_ptr<QTextDocument> copy(doc->clone());
    copy->setTextWidth(view_->viewport()->width());
    return chrome + frame + qCeil(copy->size().height());
}

QString CodePreviewContent::sqlText() const { return view_->toPlainText(); }

// The failed statement's lines, tinted in the danger color, scrolled to.
void CodePreviewContent::markFailed() {
    if (failed_ < 0 || failed_ >= lines_.size()) {
        view_->setExtraSelections({});
        return;
    }
    QColor tint = uikit::color(Token::Danger);
    tint.setAlpha(kFailedTintAlpha);
    QList<QTextEdit::ExtraSelection> marks;
    for (int line = lines_[failed_].first; line <= lines_[failed_].second; ++line) {
        QTextEdit::ExtraSelection mark;
        mark.cursor = QTextCursor(view_->document()->findBlockByNumber(line));
        mark.format.setBackground(tint);
        mark.format.setProperty(QTextFormat::FullWidthSelection, true);
        marks.append(mark);
    }
    view_->setExtraSelections(marks);
    view_->setTextCursor(QTextCursor(view_->document()->findBlockByNumber(lines_[failed_].first)));
    view_->ensureCursorVisible();
}

void CodePreviewContent::showFailure(const QString& error, int failedStatement, const QString& where) {
    failure_ = error;
    failed_ = failedStatement >= 0 && failedStatement < lines_.size() ? failedStatement : -1;
    setBusy(false);
    QString heading = tr("Nothing was saved.");
    if (failed_ >= 0) {
        heading = where.isEmpty() ? tr("Nothing was saved. Statement %1 failed:").arg(failed_ + 1)
                                  : tr("Nothing was saved. Statement %1 failed (%2):").arg(failed_ + 1).arg(where);
    }
    error_->setText(heading + QLatin1Char('\n') + error);
    error_->show();
    showRow_->setVisible(!where.isEmpty());
    markFailed();
    emit contentChanged();
}

void CodePreviewContent::showBlocked(const QString& message) {
    failed_ = -1;
    setBusy(false);
    commit_->setEnabled(false);
    error_->setText(message);
    error_->show();
    showRow_->show();
    markFailed();
    emit contentChanged();
}

void CodePreviewContent::clickCommit() { commit_->click(); }

void CodePreviewContent::setBusy(bool busy) {
    commit_->setEnabled(!busy && count_ > 0);
    commit_->setText(busy ? tr("Committing…") : tr("Commit"));
}

CodePreview::CodePreview(uikit::FramelessWindow* host)
    : QWidget(host), host_(host), content_(new CodePreviewContent(false, this)) {
    setObjectName(QStringLiteral("CodePreviewPopover"));
    hide();
    host->installEventFilter(this);
    wire(content_);
    connect(content_, &CodePreviewContent::windowRequested, this, &CodePreview::windowRequested);
    connect(content_, &CodePreviewContent::contentChanged, this, [this] {
        if (open_) place();
    });
}

void CodePreview::wire(CodePreviewContent* content) {
    connect(content, &CodePreviewContent::commitRequested, this, &CodePreview::commitRequested);
    connect(content, &CodePreviewContent::discardRequested, this, &CodePreview::discardRequested);
    connect(content, &CodePreviewContent::showRowRequested, this, &CodePreview::showRowRequested);
}

void CodePreview::present(const QList<rowan::TableChanges>& changes, const rowan::CommitPlan& plan, const QRect& anchor) {
    anchor_ = anchor;
    content_->setChanges(changes, plan);
    open_ = true;
    show();
    place();  // shown first, so the card lays out now and its height is measured at its real width
    raise();
    uikit::popIn(this);
    content_->view()->setFocus();
}

void CodePreview::close() {
    if (!open_) return;
    open_ = false;
    uikit::popOut(this);
    if (QWidget* parent = parentWidget()) parent->setFocus();
}

CodePreviewContent* CodePreview::shown() const {
    if (open_) return content_;
    return windowContent_ ? windowContent_.data() : nullptr;
}

// Its own window, resizable, which follows the changes until it's closed.
void CodePreview::openWindow(const QList<rowan::TableChanges>& changes, const rowan::CommitPlan& plan) {
    close();
    if (!window_) {
        auto* window = new uikit::FramelessWindow;
        window->setAttribute(Qt::WA_DeleteOnClose);
        window->setObjectName(QStringLiteral("CodePreviewWindow"));
        window->setWindowTitle(tr("Pending Changes"));
        window->statusBar()->hide();
        auto* content = new CodePreviewContent(true, window);
        window->setContent(content);
        window->resize(kWindowSize);
        wire(content);
        window_ = window;
        windowContent_ = content;
    }
    windowContent_->setChanges(changes, plan);
    window_->show();
    window_->raise();
    window_->activateWindow();
}

// Under the anchor, its left edge on the anchor's, kept inside the window.
QRect CodePreview::cardRect(int cardHeight) const {
    const QSize size(qMin(kCardWidth, width() - 2 * metric::s12), qMin(cardHeight, height() - 2 * metric::s12));
    QPoint at = anchor_.bottomLeft() - QPoint(0, host_->titleBarBottom()) + QPoint(0, metric::s4);
    at.setX(qBound(metric::s12, at.x(), width() - size.width() - metric::s12));
    at.setY(qBound(metric::s4, at.y(), qMax(metric::s4, height() - size.height() - metric::s12)));
    return {at, size};
}

// As tall as the SQL needs, from kCardMinHeight to kCardMaxShare of the window; longer
// SQL scrolls. Laid out at the tallest first, so the text wraps at its real width.
void CodePreview::place() {
    setGeometry(host_->rect().adjusted(0, host_->titleBarBottom(), 0, 0));
    const int tallest = qMax(kCardMinHeight, int(host_->height() * kCardMaxShare));
    content_->setGeometry(cardRect(tallest));
    content_->setGeometry(cardRect(qBound(kCardMinHeight, content_->contentHeight(), tallest)));
    update();
}

void CodePreview::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF body = QRectF(content_->geometry()).adjusted(0.5, 0.5, -0.5, -0.5);
    uikit::paintSoftShadow(&p, body, metric::radiusPopover);
    p.setPen(QPen(uikit::color(Token::Separator), metric::hairline));
    p.setBrush(uikit::color(Token::BgElevated));
    p.drawRoundedRect(body, metric::radiusPopover, metric::radiusPopover);
}

void CodePreview::mousePressEvent(QMouseEvent* event) {
    if (!content_->geometry().contains(event->position().toPoint())) close();
}

void CodePreview::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_Escape) {
        close();
        return;
    }
    QWidget::keyPressEvent(event);
}

bool CodePreview::eventFilter(QObject* watched, QEvent* event) {
    if (watched == host_ && event->type() == QEvent::Resize && open_) place();
    return QWidget::eventFilter(watched, event);
}
