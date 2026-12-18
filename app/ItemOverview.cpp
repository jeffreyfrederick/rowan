#include "ItemOverview.h"

#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLocale>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QTableView>
#include <QVBoxLayout>

#include "GridDelegate.h"
#include "uikit/EdgeFade.h"
#include "uikit/GridHeader.h"
#include "uikit/Icons.h"
#include "uikit/Theme.h"

using uikit::FontRole;
using uikit::Token;
namespace metric = uikit::metric;

namespace {

constexpr int kSortRole = Qt::UserRole + 101;  // numbers sort as numbers
constexpr int kNameRole = Qt::UserRole + 102;  // the bare name, for opening
constexpr int kArgsRole = Qt::UserRole + 103;  // a function's argument types
constexpr int kIconRole = Qt::UserRole + 104;  // the name's icon, drawn again when the theme changes
constexpr int kMaxColumnWidth = 360;

QStandardItem* cell(const QString& text, const QVariant& sort = {}, bool number = false) {
    auto* item = new QStandardItem(text);
    item->setData(sort.isValid() ? sort : QVariant(text.toLower()), kSortRole);
    item->setFont(uikit::font(FontRole::Data));
    item->setData(int((number ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter), Qt::TextAlignmentRole);
    item->setEditable(false);
    return item;
}

// The name's icon in the theme's secondary text color.
void setIcon(QStandardItem* item, const QString& icon) {
    item->setData(icon, kIconRole);
    item->setIcon(uikit::icons::icon(icon, uikit::color(Token::TextSecondary), metric::iconSmall));
}

}  // namespace

QString formatBytes(qint64 bytes) {
    if (bytes < 0) return {};
    static const char* const units[] = {"bytes", "KB", "MB", "GB", "TB"};
    double size = double(bytes);
    int unit = 0;
    while (size >= 1024 && unit < 4) {
        size /= 1024;
        ++unit;
    }
    // One decimal while it says something, as Finder does: 1.5 MB, 392 KB.
    const int decimals = unit > 0 && size < 10 ? 1 : 0;
    return QStringLiteral("%1 %2").arg(QLocale().toString(size, 'f', decimals), QLatin1String(units[unit]));
}

ItemOverview::ItemOverview(QWidget* parent) : QWidget(parent) {
    setObjectName(QStringLiteral("ItemOverview"));
    title_ = new QLabel(this);
    title_->setFont(uikit::font(FontRole::Title));
    summary_ = new QLabel(this);
    summary_->setProperty("role", "secondary");
    model_ = new QStandardItemModel(this);
    sorted_ = new QSortFilterProxyModel(this);
    sorted_->setSourceModel(model_);
    sorted_->setSortRole(kSortRole);
    table_ = new QTableView(this);
    table_->setObjectName(QStringLiteral("ItemOverviewTable"));
    table_->setAccessibleName(tr("Items"));
    table_->setModel(sorted_);
    table_->setFrameShape(QFrame::NoFrame);
    table_->setShowGrid(false);
    table_->setWordWrap(false);
    table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table_->setSelectionBehavior(QAbstractItemView::SelectRows);
    table_->setSelectionMode(QAbstractItemView::SingleSelection);
    table_->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    table_->setIconSize({metric::iconSmall, metric::iconSmall});
    table_->setItemDelegate(new GridDelegate(table_));
    table_->verticalHeader()->hide();
    table_->setHorizontalHeader(new uikit::GridHeader(table_));
    table_->verticalHeader()->setSectionResizeMode(QHeaderView::Fixed);
    uikit::styleGrid(table_);
    GridDelegate::installRowTab(table_);
    table_->horizontalHeader()->setDefaultAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    table_->horizontalHeader()->setHighlightSections(false);
    table_->horizontalHeader()->setStretchLastSection(true);
    table_->setSortingEnabled(true);
    uikit::EdgeFade::install(table_, Token::BgWindow, Qt::Horizontal);
    table_->installEventFilter(this);
    connect(table_, &QAbstractItemView::doubleClicked, this, &ItemOverview::choose);

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(metric::s16, metric::s16, metric::s16, 0);
    layout->setSpacing(metric::s4);
    layout->addWidget(title_);
    layout->addWidget(summary_);
    layout->addSpacing(metric::s8);
    layout->addWidget(table_, 1);
    // Icons are drawn in the theme's colors, so a theme switch draws them again.
    connect(&uikit::Theme::instance(), &uikit::Theme::changed, this, [this] {
        for (int row = 0; row < model_->rowCount(); ++row)
            if (QStandardItem* name = model_->item(row, 0); name && name->data(kIconRole).isValid())
                setIcon(name, name->data(kIconRole).toString());
    });
}

void ItemOverview::showTables(const QString& schema, const QList<rowan::TableInfo>& items, bool views) {
    section_ = views ? Section::Views : Section::Tables;
    schema_ = schema;
    model_->clear();
    model_->setHorizontalHeaderLabels({tr("Name"), tr("Kind"), tr("Rows"), tr("Size"), tr("Comment")});
    qint64 bytes = 0;
    for (const rowan::TableInfo& info : items) {
        const bool view = info.kind == rowan::TableInfo::Kind::View || info.kind == rowan::TableInfo::Kind::MaterializedView;
        if (view != views) continue;
        QStandardItem* name = cell(info.ref.name);
        name->setData(info.ref.name, kNameRole);
        setIcon(name, view ? QStringLiteral("eye") : QStringLiteral("table-2"));
        QString kind;
        switch (info.kind) {
        case rowan::TableInfo::Kind::Table: kind = tr("Table"); break;
        case rowan::TableInfo::Kind::View: kind = tr("View"); break;
        case rowan::TableInfo::Kind::MaterializedView: kind = tr("Materialized view"); break;
        case rowan::TableInfo::Kind::Foreign: kind = tr("Foreign table"); break;
        }
        const QString rows = info.estimatedRows >= 0 ? QLocale().toString(info.estimatedRows) : QString();
        if (info.totalBytes > 0) bytes += info.totalBytes;
        model_->appendRow({name, cell(kind), cell(rows, info.estimatedRows, true),
                           cell(formatBytes(info.totalBytes), info.totalBytes, true), cell(info.comment)});
    }
    title_->setText(views ? tr("Views in %1").arg(schema) : tr("Tables in %1").arg(schema));
    const int count = model_->rowCount();
    const QString itemCount = count == 1 ? tr("1 item") : tr("%1 items").arg(count);
    summary_->setText(views || bytes <= 0 ? itemCount : tr("%1 · %2").arg(itemCount).arg(formatBytes(bytes)));
    table_->sortByColumn(0, Qt::AscendingOrder);
    fit();
}

void ItemOverview::showFunctions(const QString& schema, const QList<rowan::CatalogFunction>& functions, bool procedures) {
    section_ = procedures ? Section::Procedures : Section::Functions;
    schema_ = schema;
    model_->clear();
    model_->setHorizontalHeaderLabels({tr("Name"), tr("Arguments"), tr("Returns")});
    for (const rowan::CatalogFunction& f : functions) {
        if (f.schema != schema) continue;
        QStandardItem* name = cell(f.name);
        name->setData(f.name, kNameRole);
        setIcon(name, procedures ? QStringLiteral("square-terminal") : QStringLiteral("square-function"));
        model_->appendRow({name, cell(f.arguments), cell(f.result)});
    }
    title_->setText(procedures ? tr("Procedures in %1").arg(schema) : tr("Functions in %1").arg(schema));
    summary_->setText(model_->rowCount() == 1 ? tr("1 item") : tr("%1 items").arg(model_->rowCount()));
    table_->sortByColumn(0, Qt::AscendingOrder);
    fit();
}

void ItemOverview::showObjects(const QString& schema, const QList<rowan::CatalogObject>& objects, bool types) {
    section_ = types ? Section::Types : Section::Sequences;
    schema_ = schema;
    model_->clear();
    model_->setHorizontalHeaderLabels({tr("Name"), types ? tr("Kind") : tr("Owned by")});
    for (const rowan::CatalogObject& o : objects) {
        if (o.schema != schema) continue;
        QStandardItem* name = cell(o.name);
        name->setData(o.name, kNameRole);
        setIcon(name, types ? QStringLiteral("shapes") : QStringLiteral("list-ordered"));
        model_->appendRow({name, cell(o.detail)});
    }
    title_->setText(types ? tr("Types in %1").arg(schema) : tr("Sequences in %1").arg(schema));
    summary_->setText(model_->rowCount() == 1 ? tr("1 item") : tr("%1 items").arg(model_->rowCount()));
    table_->sortByColumn(0, Qt::AscendingOrder);
    fit();
}

void ItemOverview::fit() {
    table_->resizeColumnsToContents();
    QHeaderView* header = table_->horizontalHeader();
    for (int c = 0; c < header->count() - 1; ++c)
        header->resizeSection(c, qBound(metric::s24 * 4, header->sectionSize(c) + metric::s16, kMaxColumnWidth));
    if (sorted_->rowCount() > 0) table_->setCurrentIndex(sorted_->index(0, 0));
}

void ItemOverview::choose(const QModelIndex& index) {
    if (!index.isValid()) return;
    const QModelIndex name = sorted_->index(index.row(), 0);
    const QString bare = name.data(kNameRole).toString();
    if (section_ == Section::Sequences || section_ == Section::Types) {
        emit objectChosen({schema_, bare}, section_ == Section::Types ? rowan::SourceKind::Type : rowan::SourceKind::Sequence);
        return;
    }
    if (section_ == Section::Functions || section_ == Section::Procedures) {
        // The catalog has declared arguments; the sidebar's helper reduces them to types.
        emit functionChosen({schema_, bare}, sorted_->index(index.row(), 1).data().toString());
    } else {
        emit tableChosen({schema_, bare});
    }
}

bool ItemOverview::eventFilter(QObject* watched, QEvent* event) {
    if (watched == table_ && event->type() == QEvent::KeyPress) {
        const int key = static_cast<QKeyEvent*>(event)->key();
        if (key == Qt::Key_Return || key == Qt::Key_Enter) {
            choose(table_->currentIndex());
            return true;
        }
    }
    return QWidget::eventFilter(watched, event);
}
