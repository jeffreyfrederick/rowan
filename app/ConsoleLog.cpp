#include "ConsoleLog.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMimeData>
#include <QPainter>
#include <QTextBlock>
#include <QPlainTextEdit>
#include <QScrollBar>
#include <QSettings>
#include <QVBoxLayout>

#include "SqlEditor.h"
#include "uikit/EmptyState.h"
#include "uikit/IconButton.h"
#include "uikit/SegmentedControl.h"
#include "uikit/Theme.h"

using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kHeaderHeight = metric::barHeight;
constexpr int kDefaultHeight = 160;
const QString kHighlightKey = QStringLiteral("console/highlight");
const QString kFilterKey = QStringLiteral("console/filter");  // 0 All, 1 Data, 2 Meta
const QString kStampFormat = QStringLiteral("HH:mm:ss");
const QString kStampGap = QStringLiteral("  ");

}  // namespace

// The log's text: each statement wraps, its time in a column of its own at the left
// that stays put, so long statements read whole with every time in view.
class ConsoleView : public QPlainTextEdit {
public:
    explicit ConsoleView(QWidget* parent) : QPlainTextEdit(parent), gutter_(new Gutter(this)) {
        connect(this, &QPlainTextEdit::updateRequest, gutter_, [this](const QRect& rect, int dy) {
            if (dy) gutter_->scroll(0, dy);
            else gutter_->update(0, rect.y(), gutter_->width(), rect.height());
        });
        connect(&uikit::Theme::instance(), &uikit::Theme::changed, gutter_, qOverload<>(&QWidget::update));
        fit();
    }

    // One statement, its time beside it; the oldest goes past the limit.
    void addLine(const QString& stamp, const QString& sql) {
        if (stamps_.size() >= ConsoleLog::kMaxEntries) {
            QTextCursor first(document()->firstBlock());
            first.movePosition(QTextCursor::NextBlock, QTextCursor::KeepAnchor);
            first.removeSelectedText();
            stamps_.removeFirst();
        }
        stamps_.append(stamp);
        appendPlainText(sql);
    }
    void clearLines() {
        stamps_.clear();
        clear();
    }
    int lines() const { return int(stamps_.size()); }
    QString stamp(int block) const { return stamps_.value(block); }
    // Each line with its time, as it reads.
    QString fullText() const {
        QStringList out;
        int i = 0;
        for (QTextBlock b = document()->firstBlock(); b.isValid() && i < stamps_.size(); b = b.next(), ++i)
            out.append(stamps_[i] + kStampGap + b.text());
        return out.join(QLatin1Char('\n'));
    }
    int gutterWidth() const { return gutter_->width(); }
    // The font changed: the column fits its times again.
    void fit() {
        const QFontMetrics fm(font());
        // The time, then a gap; the document's own margin adds to it.
        const int width = metric::s8 + fm.horizontalAdvance(QStringLiteral("00:00:00")) + metric::s8;
        setViewportMargins(width, 0, 0, 0);
        gutter_->setGeometry(contentsRect().left(), contentsRect().top(), width, contentsRect().height());
        gutter_->update();
    }

protected:
    void resizeEvent(QResizeEvent* event) override {
        QPlainTextEdit::resizeEvent(event);
        fit();
    }
    void changeEvent(QEvent* event) override {
        QPlainTextEdit::changeEvent(event);
        if (event->type() == QEvent::FontChange) fit();
    }
    // Copied lines keep their times, as the log shows them.
    QMimeData* createMimeDataFromSelection() const override {
        const QTextCursor cursor = textCursor();
        QTextBlock block = document()->findBlock(cursor.selectionStart());
        const QTextBlock last = document()->findBlock(cursor.selectionEnd());
        QStringList lines;
        while (block.isValid()) {
            const int from = qMax(cursor.selectionStart(), block.position()) - block.position();
            const int to = qMin(cursor.selectionEnd(), block.position() + block.length() - 1) - block.position();
            const QString part = block.text().mid(from, qMax(0, to - from));
            lines.append(from == 0 ? stamps_.value(block.blockNumber()) + kStampGap + part : part);
            if (block == last) break;
            block = block.next();
        }
        auto* data = new QMimeData;
        data->setText(lines.join(QLatin1Char('\n')));
        return data;
    }

private:
    class Gutter : public QWidget {
    public:
        explicit Gutter(ConsoleView* view) : QWidget(view), view_(view) {}

    protected:
        void paintEvent(QPaintEvent* event) override {
            QPainter p(this);
            p.setFont(view_->font());
            p.setPen(uikit::color(Token::TextSecondary));
            const int line = QFontMetrics(view_->font()).lineSpacing();
            QTextBlock block = view_->firstVisibleBlock();
            qreal top = view_->blockBoundingGeometry(block).translated(view_->contentOffset()).top();
            while (block.isValid() && top <= event->rect().bottom()) {
                if (block.isVisible())
                    p.drawText(QRectF(metric::s8, top, width() - metric::s8, line), Qt::AlignLeft | Qt::AlignTop,
                               view_->stamp(block.blockNumber()));
                top += view_->blockBoundingRect(block).height();
                block = block.next();
            }
        }

    private:
        ConsoleView* view_;
    };

    Gutter* gutter_;
    QStringList stamps_;  // each line's time, in line order
};

ConsoleLog::ConsoleLog(QWidget* parent)
    : QWidget(parent),
      view_(new ConsoleView(this)),
      highlight_(new SqlHighlight(view_->document())),
      highlightButton_(new uikit::IconButton(QStringLiteral("code"), tr("Syntax Highlighting"), this)),
      empty_(new uikit::EmptyState(QStringLiteral("square-terminal"), tr("Every statement Rowan sends shows here"), this)),
      filterControl_(new uikit::SegmentedControl({tr("All"), tr("Data"), tr("Meta")}, this)) {
    setObjectName(QStringLiteral("ConsoleLog"));
    resize(width(), kDefaultHeight);
    auto* title = new QLabel(tr("Console"), this);
    title->setFont(uikit::font(uikit::FontRole::SectionLabel));
    title->setProperty("role", "secondary");
    auto* clearButton = new uikit::IconButton(QStringLiteral("trash-2"), tr("Clear the Console"), this);
    filterControl_->setObjectName(QStringLiteral("ConsoleFilter"));
    filterControl_->setAccessibleName(tr("Show queries"));
    filterControl_->setToolTip(tr("All queries, data queries only (what you run and commit), or meta queries only "
                                  "(what Rowan reads for itself)"));
    filterControl_->setFitToLabels(true);
    filterControl_->setLabelPadding(metric::s8);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(metric::s12, 0, metric::s8, 0);
    header->setSpacing(metric::s4);
    header->addWidget(title);
    header->addStretch();
    header->addWidget(filterControl_);
    header->addSpacing(metric::s4);
    header->addWidget(highlightButton_);
    header->addWidget(clearButton);
    auto* headerHost = new QWidget(this);
    headerHost->setFixedHeight(kHeaderHeight);
    headerHost->setLayout(header);

    view_->setObjectName(QStringLiteral("ConsoleText"));
    view_->setReadOnly(true);
    view_->setFrameShape(QFrame::NoFrame);
    view_->setLineWrapMode(QPlainTextEdit::WidgetWidth);  // wrapped under its own start, not scrolled sideways
    view_->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    view_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    view_->document()->setDocumentMargin(metric::s8);
    view_->setFont(uikit::font(uikit::FontRole::Code));
    view_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    view_->setAccessibleName(tr("Console"));
    connect(&uikit::Theme::instance(), &uikit::Theme::metricsChanged, view_, [this] {
        view_->setFont(uikit::font(uikit::FontRole::Code));
        view_->fit();
    });

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    layout->addWidget(headerHost);
    layout->addWidget(view_, 1);
    layout->addWidget(empty_, 1);
    showEmpty();

    setHighlighting(QSettings().value(kHighlightKey, true).toBool());
    const int saved = QSettings().value(kFilterKey, 0).toInt();
    setFilter(saved == 1 ? Filter::Data : saved == 2 ? Filter::Meta : Filter::All);
    connect(filterControl_, &uikit::SegmentedControl::currentChanged, this,
            [this](int index) { setFilter(index == 1 ? Filter::Data : index == 2 ? Filter::Meta : Filter::All); });
    connect(highlightButton_, &uikit::IconButton::clicked, this, [this] { setHighlighting(!isHighlighting()); });
    connect(clearButton, &uikit::IconButton::clicked, this, &ConsoleLog::clear);
    connect(&rowan::StatementLog::instance(), &rowan::StatementLog::logged, this, &ConsoleLog::append);
}

void ConsoleLog::setSource(const QString& source) { source_ = source; }

QString ConsoleLog::statement(const rowan::StatementLog::Entry& entry) {
    QString sql = entry.sql.simplified();
    if (sql.size() > kMaxShown)
        sql = sql.left(kMaxShown) + tr(" … (%1 characters)").arg(QLocale().toString(entry.sql.size()));
    return sql;
}

QString ConsoleLog::line(const rowan::StatementLog::Entry& entry) {
    return entry.at.toString(kStampFormat) + kStampGap + statement(entry);
}

void ConsoleLog::append(const rowan::StatementLog::Entry& entry) {
    if (entry.source != source_) return;
    entries_.append(entry);
    if (entries_.size() > kMaxEntries) entries_.removeFirst();
    if (!shows(entry)) return;
    QScrollBar* bar = view_->verticalScrollBar();
    const bool atEnd = bar->value() == bar->maximum();  // reading back up isn't interrupted
    appendLine(entry);
    showEmpty();
    if (atEnd) bar->setValue(bar->maximum());
}

bool ConsoleLog::shows(const rowan::StatementLog::Entry& entry) const {
    using Kind = rowan::StatementLog::Kind;
    return filter_ == Filter::All || (filter_ == Filter::Data) == (entry.kind == Kind::Data);
}

void ConsoleLog::appendLine(const rowan::StatementLog::Entry& entry) {
    view_->addLine(entry.at.toString(kStampFormat), statement(entry));
}

// The kept entries again, through the new filter, the newest in view.
void ConsoleLog::setFilter(Filter filter) {
    const int index = filter == Filter::Data ? 1 : filter == Filter::Meta ? 2 : 0;
    if (filterControl_->currentIndex() != index) filterControl_->setCurrentIndex(index);
    QSettings().setValue(kFilterKey, index);
    if (filter == filter_) return;
    filter_ = filter;
    view_->clearLines();
    for (const rowan::StatementLog::Entry& entry : std::as_const(entries_))
        if (shows(entry)) appendLine(entry);
    showEmpty();
    view_->verticalScrollBar()->setValue(view_->verticalScrollBar()->maximum());
}

void ConsoleLog::clear() {
    entries_.clear();
    view_->clearLines();
    showEmpty();
}

void ConsoleLog::showEmpty() {
    const bool empty = entryCount() == 0;
    empty_->setVisible(empty);
    view_->setVisible(!empty);
}

int ConsoleLog::entryCount() const { return view_->lines(); }

QString ConsoleLog::text() const { return view_->fullText(); }

QPlainTextEdit* ConsoleLog::view() const { return view_; }

int ConsoleLog::timeColumnWidth() const { return view_->gutterWidth(); }

bool ConsoleLog::isHighlighting() const { return highlight_->isEnabled(); }

void ConsoleLog::setHighlighting(bool on) {
    highlight_->setEnabled(on);
    highlightButton_->setIcon(QStringLiteral("code"), on ? tr("Turn Off Syntax Highlighting") : tr("Turn On Syntax Highlighting"));
    QSettings().setValue(kHighlightKey, on);
}

void ConsoleLog::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.fillRect(rect(), uikit::color(Token::BgWindow));
    p.fillRect(0, 0, width(), metric::hairline, uikit::color(Token::Separator));
}
