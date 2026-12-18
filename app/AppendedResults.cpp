#include "AppendedResults.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QScrollBar>
#include <QTableView>
#include <QVBoxLayout>

#include "GridClipboard.h"
#include "GridDelegate.h"
#include "uikit/EdgeFade.h"
#include "uikit/GridHeader.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kShownRows = 10;  // a block shows this many rows, then scrolls inside
constexpr int kMaxColumnWidth = 360;

}  // namespace

AppendedResults::AppendedResults(QWidget* parent) : QScrollArea(parent) {
    setObjectName(QStringLiteral("AppendedResults"));
    setFrameShape(QFrame::NoFrame);
    setWidgetResizable(true);
    body_ = new QWidget(this);
    body_->setObjectName(QStringLiteral("AppendedBody"));
    layout_ = new QVBoxLayout(body_);
    layout_->setContentsMargins(metric::s12, metric::s8, metric::s12, metric::s12);
    layout_->setSpacing(metric::s16);
    layout_->addStretch(1);
    setWidget(body_);
}

void AppendedResults::clear() {
    for (const Block& block : std::as_const(blocks_)) delete block.widget;
    blocks_.clear();
    verticalScrollBar()->setValue(0);
}

void AppendedResults::addBlock(const QString& title, const QString& sql, const QString& outcome, QAbstractItemModel* model,
                               const QString& error) {
    auto* block = new QWidget(body_);
    auto* layout = new QVBoxLayout(block);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(metric::s4);

    // The statement's name, what it did, then its first line of SQL.
    auto* heading = new QHBoxLayout;
    heading->setSpacing(metric::s8);
    auto* name = new QLabel(title, block);
    name->setFont(uikit::font(FontRole::UiMedium));
    auto* what = new QLabel(error.isEmpty() ? outcome : error, block);
    what->setProperty("role", error.isEmpty() ? "secondary" : "danger");
    what->setTextInteractionFlags(Qt::TextSelectableByMouse);
    heading->addWidget(name);
    heading->addWidget(what, 1);
    layout->addLayout(heading);
    auto* statement = new QLabel(sql.section(QLatin1Char('\n'), 0, 0).trimmed(), block);
    statement->setFont(uikit::font(FontRole::Code));
    statement->setProperty("role", "secondary");
    statement->setToolTip(sql);
    statement->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(statement);

    Block entry;
    entry.widget = block;
    entry.outcome = error.isEmpty() ? outcome : error;
    if (model && model->columnCount() > 0) {
        auto* table = new QTableView(block);
        table->setModel(model);
        table->setItemDelegate(new GridDelegate(table));
        table->setHorizontalHeader(new uikit::GridHeader(table));
        table->setFrameShape(QFrame::NoFrame);
        table->setShowGrid(false);
        table->setWordWrap(false);
        table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        table->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        table->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
        table->verticalHeader()->hide();
        table->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
        uikit::styleGrid(table);
        GridDelegate::installRowTab(table);
        table->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
        table->horizontalHeader()->setFont(uikit::font(FontRole::Ui));
        gridclipboard::installCopy(table);
        uikit::EdgeFade::install(table, Token::BgWindow, Qt::Horizontal);
        table->resizeColumnsToContents();
        for (int c = 0; c < table->horizontalHeader()->count(); ++c)
            if (table->horizontalHeader()->sectionSize(c) > kMaxColumnWidth) table->horizontalHeader()->resizeSection(c, kMaxColumnWidth);
        // As tall as its rows, up to ten; more scroll inside it.
        const int rows = qMax(1, qMin(model->rowCount(), kShownRows));
        table->setFixedHeight(table->horizontalHeader()->sizeHint().height() +
                              rows * table->verticalHeader()->defaultSectionSize() + 2 * table->frameWidth() + 1);
        layout->addWidget(table);
        entry.table = table;
    }
    layout_->insertWidget(layout_->count() - 1, block);  // before the stretch
    blocks_.append(entry);
}

QTableView* AppendedResults::tableAt(int block) const { return blocks_.value(block).table; }

QString AppendedResults::outcomeAt(int block) const { return blocks_.value(block).outcome; }
