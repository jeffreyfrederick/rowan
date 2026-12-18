#include "Inspector.h"

#include <QApplication>
#include <QClipboard>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QTimer>
#include <QLabel>
#include <QPainter>
#include <QScrollBar>
#include <QTextBlock>
#include <QAbstractTextDocumentLayout>
#include <QTextCursor>
#include <QtMath>
#include <QTextBrowser>
#include <QVariantAnimation>
#include <QVBoxLayout>

#include "SqlEditor.h"
#include "uikit/EdgeFade.h"
#include "uikit/EmptyState.h"
#include "uikit/IconButton.h"
#include "uikit/Motion.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kMaxValueChars = 20000;  // past this a value is cut; the grid's copy has it all
constexpr int kMaxCodeLines = 16;      // a longer statement scrolls inside its block
constexpr int kCopiedMs = 1500;

// JSON objects and arrays read better laid out; anything else stays as it is.
QString displayValue(const QString& value) {
    const QString trimmed = value.trimmed();
    if (trimmed.startsWith(QLatin1Char('{')) || trimmed.startsWith(QLatin1Char('['))) {
        QJsonParseError error;
        const QJsonDocument doc = QJsonDocument::fromJson(trimmed.toUtf8(), &error);
        if (error.error == QJsonParseError::NoError)
            return QString::fromUtf8(doc.toJson(QJsonDocument::Indented)).trimmed();
    }
    return value;
}

}  // namespace

Inspector::Inspector(QWidget* parent)
    : QWidget(parent), panel_(new QWidget(this)), title_(new QLabel), slide_(new QVariantAnimation(this)) {
    setObjectName(QStringLiteral("Inspector"));
    setAccessibleName(tr("Right Sidebar"));

    // The panel keeps its full width and is clipped while the column slides.
    QWidget* panel = panel_;
    panel->setFixedWidth(panelWidth_);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(metric::s12, metric::s12, metric::s4, 0);
    layout->setSpacing(metric::s8);

    title_->setParent(panel);
    title_->setFont(uikit::font(FontRole::SectionLabel));
    title_->setProperty("role", "secondary");
    layout->addWidget(title_);

    empty_ = new uikit::EmptyState(QStringLiteral("rows-3"), {}, panel);
    empty_->setObjectName(QStringLiteral("InspectorEmpty"));
    layout->addWidget(empty_, 1);

    auto* text = new QTextBrowser(panel);
    text->setObjectName(QStringLiteral("InspectorText"));
    text->setAccessibleName(tr("Row values"));
    text->setReadOnly(true);
    text->setFrameShape(QFrame::NoFrame);
    text->setLineWrapMode(QTextEdit::WidgetWidth);
    text->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    text->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    text->setOpenLinks(false);  // links name things in Rowan; the window follows them
    text->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard |
                                  Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    connect(text, &QTextBrowser::anchorClicked, this, &Inspector::linkActivated);
    text->viewport()->setAutoFillBackground(false);
    text->setStyleSheet(QStringLiteral("background: transparent;"));
    text->document()->setDocumentMargin(0);
    text->hide();
    layout->addWidget(text, 1);
    body_ = text;
    detail_ = new RowDetail(panel);
    detail_->hide();
    layout->addWidget(detail_, 1);
    uikit::EdgeFade::install(text, Token::BgSidebar, Qt::Vertical);

    // The SQL block: a heading with a copy button beside it, then the statement.
    codeBox_ = new QWidget(panel);
    auto* codeLayout = new QVBoxLayout(codeBox_);
    codeLayout->setContentsMargins(0, 0, metric::s8, 0);
    codeLayout->setSpacing(metric::s4);
    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 0);
    codeLabel_ = new QLabel(codeBox_);
    codeLabel_->setFont(uikit::font(FontRole::SectionLabel));
    codeLabel_->setProperty("role", "secondary");
    copied_ = new QLabel(tr("Copied"), codeBox_);
    copied_->setProperty("role", "secondary");
    copied_->hide();
    copy_ = new uikit::IconButton(QStringLiteral("copy"), tr("Copy Statement (Ctrl+Shift+C)"), codeBox_);
    copy_->setObjectName(QStringLiteral("CopyCode"));
    header->addWidget(codeLabel_);
    header->addStretch();
    header->addWidget(copied_);
    header->addWidget(copy_);
    codeLayout->addLayout(header);
    code_ = new SqlEditor(codeBox_);
    code_->setObjectName(QStringLiteral("InspectorCode"));
    code_->setAccessibleName(tr("Statement"));
    code_->setReadOnly(true);
    code_->setPlaceholderText({});
    // Lines as written, like the editor: a long one scrolls sideways instead of wrapping.
    code_->setLineWrapMode(QPlainTextEdit::NoWrap);
    code_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    code_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    codeLayout->addWidget(code_);
    codeLayout->addStretch();
    codeBox_->hide();
    layout->addWidget(codeBox_);

    copiedTimer_ = new QTimer(this);
    copiedTimer_->setSingleShot(true);
    copiedTimer_->setInterval(kCopiedMs);
    connect(copiedTimer_, &QTimer::timeout, copied_, &QWidget::hide);
    connect(copy_, &uikit::IconButton::clicked, this, &Inspector::copyCode);

    slide_->setDuration(metric::motionPanel);
    slide_->setEasingCurve(QEasingCurve::OutCubic);
    connect(slide_, &QVariantAnimation::valueChanged, this, [this](const QVariant& v) { applyWidth(v.toReal()); });
    connect(slide_, &QVariantAnimation::finished, this, [this] {
        if (!shown_ || suppressed_) hide();
    });
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, &Inspector::rebuild);

    applyWidth(0);
    hide();
    showEmpty(QStringLiteral("rows-3"), tr("Select a row to see its details"));
}

QSize Inspector::sizeHint() const { return {qRound(panelWidth_ * progress_), 0}; }

void Inspector::applyWidth(qreal progress) {
    progress_ = progress;
    setFixedWidth(qRound(panelWidth_ * progress));
}

void Inspector::setPanelWidth(int width) {
    if (width == panelWidth_) return;
    panelWidth_ = width;
    panel_->setFixedWidth(width);
    if (slide_->state() != QAbstractAnimation::Running) applyWidth(progress_);
    panel_->setGeometry(0, 0, panelWidth_, height());
    fitBody();
    QTimer::singleShot(0, this, &Inspector::fitCode);
}

void Inspector::resizeEvent(QResizeEvent*) { panel_->setGeometry(0, 0, panelWidth_, height()); }

void Inspector::setShown(bool shown, bool animate) {
    if (shown == shown_ && (animate || slide_->state() != QAbstractAnimation::Running)) return;
    shown_ = shown;
    slide(animate);
}

void Inspector::setSuppressed(bool suppressed) {
    if (suppressed == suppressed_) return;
    suppressed_ = suppressed;
    slide(true);
}

void Inspector::slide(bool animate) {
    const bool open = shown_ && !suppressed_;
    slide_->stop();
    if (open) show();
    if (!animate || !uikit::motionEnabled()) {
        applyWidth(open ? 1 : 0);
        if (!open) hide();
        return;
    }
    slide_->setStartValue(progress_);
    slide_->setEndValue(open ? 1.0 : 0.0);
    slide_->start();
}

void Inspector::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), uikit::color(Token::BgSidebar));
    p.fillRect(QRect(0, 0, metric::hairline, height()), uikit::color(Token::Separator));
}

QString Inspector::title() const { return title_->text(); }

QString Inspector::emptyText() const { return empty_->isHidden() ? QString() : empty_->property("text").toString(); }

int Inspector::fieldCount() const { return detail_->isVisible() || showsDetail() ? detail_->fieldCount() : int(fields_.size()); }

bool Inspector::showsDetail() const { return !detail_->isHidden(); }

void Inspector::setDetail(const QString& title, const QList<RowDetail::Field>& fields) {
    title_->setText(title.toUpper());
    title_->show();
    fields_.clear();
    empty_->hide();
    body_->hide();
    codeBox_->hide();
    detail_->show();
    detail_->setFields(fields);
}

void Inspector::showEmpty(const QString& icon, const QString& text) {
    fields_.clear();
    title_->clear();
    title_->hide();
    empty_->setIcon(icon);
    empty_->setText(text);
    empty_->setProperty("text", text);
    empty_->show();
    detail_->hide();
    body_->hide();
    codeBox_->hide();
}

void Inspector::setRow(const QString& title, const QList<Field>& fields, const QString& code, const QString& codeLabel) {
    title_->setText(title.toUpper());
    title_->show();
    fields_ = fields;
    empty_->hide();
    detail_->hide();
    body_->show();
    const bool hasCode = !code.isEmpty();
    codeBox_->setVisible(hasCode);
    auto* layout = static_cast<QVBoxLayout*>(panel_->layout());
    // With code, the fields take only their own height and the block sits under them.
    layout->setStretchFactor(body_, hasCode ? 0 : 1);
    layout->setStretchFactor(codeBox_, hasCode ? 1 : 0);
    if (hasCode) {
        codeLabel_->setText(codeLabel.toUpper());
        if (code_->toPlainText() != code) {
            code_->setPlainText(code);
            copied_->hide();
        }
    } else {
        body_->setMinimumHeight(0);
        body_->setMaximumHeight(QWIDGETSIZE_MAX);
    }
    rebuild();
    if (hasCode) {
        fitBody();
        QTimer::singleShot(0, this, &Inspector::fitCode);  // its lines wrap once it has its width
    }
}

QString Inspector::code() const { return codeBox_->isHidden() ? QString() : code_->toPlainText(); }

void Inspector::copyCode() {
    if (codeBox_->isHidden()) return;
    QGuiApplication::clipboard()->setText(code_->toPlainText());
    copied_->show();
    copiedTimer_->start();
}

// The fields at their text's height, measured at the panel's fixed width.
void Inspector::fitBody() {
    const QMargins margins = panel_->layout()->contentsMargins();
    body_->document()->setTextWidth(panelWidth_ - margins.left() - margins.right());
    body_->setFixedHeight(qCeil(body_->document()->size().height()) + 2 * body_->frameWidth());
}

// Every wrapped line shows, up to a limit; past it the block scrolls.
void Inspector::fitCode() {
    const int lines = qMax(1, code_->document()->blockCount());
    const int shown = qMin(lines, kMaxCodeLines);
    const int padding = 2 * (int(code_->document()->documentMargin()) + code_->frameWidth());
    // Room for the sideways scrollbar only when a line is wider than the block.
    int widest = 0;
    for (const QString& line : code_->toPlainText().split(u'\n'))
        widest = qMax(widest, code_->fontMetrics().horizontalAdvance(line));
    const bool scrolls = widest + 2 * int(code_->document()->documentMargin()) > code_->viewport()->width();
    const int bar = scrolls ? code_->horizontalScrollBar()->sizeHint().height() : 0;
    code_->setFixedHeight(shown * code_->fontMetrics().lineSpacing() + padding + bar);
    const bool scrollsDown = lines > kMaxCodeLines;
    code_->setVerticalScrollBarPolicy(scrollsDown ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    // Every line shows, so there's nothing above or below to hint at. The editor's
    // line-based scroll range can still claim one more, which would fade the bottom.
    if (auto* fade = code_->viewport()->findChild<uikit::EdgeFade*>(QString(), Qt::FindDirectChildrenOnly))
        fade->setCovered(scrollsDown ? uikit::EdgeFade::Edges()
                                     : uikit::EdgeFade::Edges(uikit::EdgeFade::Top | uikit::EdgeFade::Bottom));
}

// One document for every field: it wraps long values anywhere, selects across
// fields and scrolls as one.
void Inspector::rebuild() {
    QTextBrowser* text = body_;
    if (fields_.isEmpty()) return;
    const int scroll = text->verticalScrollBar()->value();
    text->clear();
    QTextCursor cursor(text->document());

    QTextCharFormat name;
    name.setFont(uikit::font(FontRole::SectionLabel));
    name.setForeground(uikit::color(Token::TextSecondary));
    QTextCharFormat type = name;
    type.setFont(uikit::font(FontRole::Status));
    type.setForeground(uikit::color(Token::TextTertiary));
    QTextCharFormat value;
    value.setFont(uikit::font(FontRole::Data));
    value.setForeground(uikit::color(Token::TextPrimary));
    QTextCharFormat null;
    null.setFont(uikit::font(FontRole::DataItalic));
    null.setForeground(uikit::color(Token::TextTertiary));

    QTextBlockFormat label;
    label.setBottomMargin(metric::s4 / 2.0);
    QTextBlockFormat body;
    body.setBottomMargin(metric::s12);

    for (int i = 0; i < fields_.size(); ++i) {
        const Field& field = fields_[i];
        if (i == 0) cursor.setBlockFormat(label);
        else cursor.insertBlock(label);
        cursor.insertText(field.name, name);
        if (!field.type.isEmpty()) cursor.insertText(QStringLiteral("  ") + field.type, type);
        cursor.insertBlock(body);
        if (field.value.isNull()) {
            cursor.insertText(QStringLiteral("NULL"), null);
            continue;
        }
        if (field.muted) {
            cursor.insertText(field.value, null);
            continue;
        }
        if (!field.links.isEmpty()) {
            const QStringList lines = field.value.split(QLatin1Char('\n'));
            for (int line = 0; line < lines.size(); ++line) {
                if (line) cursor.insertText(QString(QChar::LineSeparator), value);
                QTextCharFormat link = value;
                if (line < field.links.size()) {
                    link.setAnchor(true);
                    link.setAnchorHref(field.links[line].toString());
                    link.setForeground(uikit::color(Token::Accent));
                }
                cursor.insertText(lines[line], link);
            }
            continue;
        }
        QString shown = field.boolean && (field.value == u"t" || field.value == u"f")
                            ? (field.value == u"t" ? QStringLiteral("true") : QStringLiteral("false"))
                            : displayValue(field.value);
        if (shown.size() > kMaxValueChars) shown = shown.left(kMaxValueChars) + QStringLiteral("…");
        // Lines within a value stay one paragraph; only fields get the gap between them.
        shown.replace(QLatin1Char('\n'), QChar::LineSeparator);
        if (shown.isEmpty()) cursor.insertText(tr("empty"), null);
        else cursor.insertText(shown, value);
    }
    text->verticalScrollBar()->setValue(scroll);
}
